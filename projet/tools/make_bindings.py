"""Generate a conservative, build-specific relocation plan using GNU readelf."""
import argparse
import hashlib
import json
import re
import subprocess
import tempfile
import zipfile
from pathlib import Path

DIGEST = "cbc7d2bbda4365407928c019d3fa0aeaed4ba9c11c4d8fbd385d25c161308db3"
MODULES = ["libmain.so","libunity.so","libil2cpp.so","lib_burst_generated.so","libc++_shared.so","libswappywrapper.so"]
HOST = "malloc calloc realloc free memcpy memmove memset memcmp strlen strcmp strncmp strchr strrchr strstr".split()
# symbol, precision, inputs and independently known expected value
MATH_CASES = [
    ("sqrtf", "float", (81,), 9),
    ("cosf", "float", (0,), 1),
    ("sinf", "float", (0,), 0),
    ("powf", "float", (2, 5), 32),
    ("cos", "double", (0,), 1),
    ("pow", "double", (3, 3), 27),
    ("exp2", "double", (5,), 32),
    ("log2f", "float", (8,), 3),
]
MATH_NAMES = [case[0] for case in MATH_CASES]
MATH_NAMES += """acos acosf asin asinf atan atanf atan2 atan2f cbrtf cosh exp
exp2f expf fmod fmodf hypot ldexp ldexpf log log10 log10f log2 logb logf modf
modff remainderf scalbn sin sinh tan tanf tanh tanhf""".split()
C_NAMES = HOST + """atoi atol bsearch qsort difftime div lldiv memchr posix_memalign
strcat strcasecmp strcspn strcpy strdup strncat strncpy strnlen strspn strtod
strtof strtol strtoll strtoul strtoull wcslen wcstod wcstof wcstol wcstoll
wcstoul wcstoull wmemchr wmemcmp snprintf vsnprintf sscanf vsscanf sprintf
getenv strlcpy""".split()
ADAPTERS = {"posix_memalign": "guestAlignedAlloc", "__cxa_atexit": "bionicAtExit",
            "__cxa_finalize": "bionicFinalize", "pthread_once": "bionicOnce"}
C_NAMES += [name for name in ADAPTERS if name not in C_NAMES]
# Only opaque host streams returned by this group may be passed to these
# functions. Bionic __sF and standard stream objects stay unresolved.
C_NAMES += """fopen fdopen fclose fflush fread fwrite fseek ftell fseeko ftello
fseeko64 ftello64 fileno feof ferror clearerr setbuf fgetc fgets fputc fputs
fprintf vfprintf fscanf getc ungetc getwc ungetwc fputwc printf vprintf puts
vasprintf isspace memrchr""".split()
ADAPTERS.update({"fseeko64": "fseeko", "ftello64": "ftello",
                 "memrchr":"guestMemrchr", "sincos":"guestSincos", "sincosf":"guestSincosf"})
MATH_NAMES.extend(["sincos", "sincosf"])
C_NAMES += """read write close lseek64 dup fsync ftruncate truncate rename remove unlink
rmdir access realpath getcwd opendir closedir time nanosleep usleep gettimeofday
clock_gettime clock_getres getpagesize inet_addr inet_pton inet_ntop""".split()
STREAM_OBJECTS={"__sF":"portStandardFiles","stdin":"guest_stdin","stdout":"guest_stdout","stderr":"guest_stderr"}
TLS_NAMES={"pthread_self":"guestThreadSelf","pthread_equal":"guestThreadEqual",
           "pthread_key_create":"guestKeyCreate","pthread_key_delete":"guestKeyDelete",
           "pthread_setspecific":"guestSetSpecific","pthread_getspecific":"guestGetSpecific"}
LOG_NAMES={"__android_log_write":"guestLogWrite","__android_log_print":"guestLogPrint",
           "__android_log_vprint":"guestLogVprint"}
ADAPTERS.update(STREAM_OBJECTS | TLS_NAMES | LOG_NAMES | {"inet_pton":"guestInetPton","inet_ntop":"guestInetNtop","lseek64":"lseek","getpagesize":"guestPageSize","clock_gettime":"guestClockTime","clock_getres":"guestClockRes","gettimeofday":"guestTimeval"})
C_NAMES += list(STREAM_OBJECTS) + list(TLS_NAMES)
LOCK_NAMES={"pthread_rwlock_init":"guestRwInit","pthread_rwlock_rdlock":"guestRwRead",
            "pthread_rwlock_wrlock":"guestRwWrite","pthread_rwlock_unlock":"guestRwUnlock"}
C_NAMES += list(LOCK_NAMES)
ADAPTERS.update(LOCK_NAMES)
SYNC_SERVICES={
    "pthread_mutexattr_init":"gmAttrInit","pthread_mutexattr_settype":"gmAttrSet",
    "pthread_mutexattr_destroy":"gAttrDestroy","pthread_mutex_init":"gmInit",
    "pthread_mutex_destroy":"gmDestroy","pthread_mutex_lock":"gmLock",
    "pthread_mutex_trylock":"gmTry","pthread_mutex_unlock":"gmUnlock",
    "pthread_condattr_init":"gmAttrInit","pthread_condattr_setclock":"gcAttrSet",
    "pthread_condattr_destroy":"gAttrDestroy","pthread_cond_init":"gcInit",
    "pthread_cond_destroy":"gcDestroy","pthread_cond_signal":"gcSignal",
    "pthread_cond_broadcast":"gcBroadcast","pthread_cond_wait":"gcWait",
    "pthread_cond_timedwait":"gcTimed","sem_init":"gsInit","sem_post":"gsPost",
    "sem_wait":"gsWait","sem_destroy":"gsDestroy","sem_getvalue":"gsValue",
    "__system_property_get":"gpGet","__system_property_find":"gpFind","__system_property_read":"gpRead",
    "gmtime":"guestGmtime","gmtime_r":"guestGmtimeR","__ctype_get_mb_cur_max":"guestMbMax",
}
SYNC_SERVICES.update({"open":"gfOpen","stat":"gfStat","stat64":"gfStat","lstat":"gfLstat",
                      "fstat":"gfFstat","fstat64":"gfFstat"})
SYNC_SERVICES.update({"mbsrtowcs":"guReadS","mbsnrtowcs":"guReadN","wcsnrtombs":"guWriteN",
                      "wcrtomb":"guWrite","mbrtowc":"guRead","mbtowc":"guLegacy","mbrlen":"guLen"})
ADAPTERS.update(SYNC_SERVICES)
C_NAMES+=list(SYNC_SERVICES)
DL_NAMES={"dlopen":"gDlOpen","dlsym":"gDlSym","dlclose":"gDlClose","dlerror":"gDlError"}
DL_NAMES.update({"dladdr":"portDlAddr","dl_iterate_phdr":"portIteratePhdr"})
ADAPTERS.update(DL_NAMES)
Z_NAMES = ["inflateInit2_", "inflate", "inflateEnd"]
MOBILE = """ANativeWindow_fromSurface ANativeWindow_acquire ANativeWindow_release
ANativeWindow_getWidth ANativeWindow_getHeight ANativeWindow_setBuffersGeometry
ASensorManager_getInstance ASensorManager_getSensorList ASensorManager_getDefaultSensor
ASensorManager_createEventQueue ASensorManager_destroyEventQueue ASensorEventQueue_hasEvents
ASensorEventQueue_getEvents ASensorEventQueue_enableSensor ASensorEventQueue_disableSensor
ASensorEventQueue_setEventRate ASensor_getType ASensor_getResolution ASensor_getMinDelay
ASensor_getName ASensor_getVendor ALooper_prepare ALooper_forThread ALooper_acquire
ALooper_release ALooper_wake ALooper_addFd ALooper_removeFd ALooper_pollOnce
AChoreographer_getInstance AChoreographer_postFrameCallback AChoreographer_postFrameCallback64""".split()
ADAPTERS["AChoreographer_postFrameCallback"]="AChoreographer_postFrameCallback64"
PORT = {"pthread_attr_init":"portAttrInit","pthread_attr_destroy":"portAttrDestroy",
        "pthread_attr_setstacksize":"portAttrStack","pthread_attr_setdetachstate":"portAttrDetach",
        "pthread_create":"portCreate","__errno":"portErrno","socket":"offSocket",
        "bind":"offAddr","connect":"offAddr","shutdown":"offListen","listen":"offListen",
        "accept":"offName","getsockname":"offName","getpeername":"offName","recv":"offRecv","send":"offSend",
        "getsockopt":"offGetOpt","setsockopt":"offSetOpt","getaddrinfo":"offResolve","freeaddrinfo":"offFree",
        "gethostbyname":"offHost","gethostbyaddr":"offHostAddr","if_nametoindex":"offInterface",
        "__FD_SET_chk":"portFdSet","__FD_ISSET_chk":"portFdIsset","sigemptyset":"portSigEmpty",
        "__assert2":"portAssert","__stack_chk_fail":"portStackFail","__register_atfork":"portAtfork",
        "android_set_abort_message":"portAbortMessage","syslog":"portSyslog","openlog":"portOpenLog",
        "closelog":"portCloseLog","__gnu_strerror_r":"portErrString","strerror_r":"portStrerrorR",
        "readdir":"portReadDir","localtime":"portLocaltime","localtime_r":"portLocaltimeR",
        "mktime":"portMktime","strftime":"portStrftime","strftime_l":"portStrftimeL",
        "setlocale":"portSetLocale","newlocale":"portNewLocale","gettid":"portThreadId","getpid":"portProcId"}
PORT.update({"mmap64":"portMmap","munmap":"portMunmap","mprotect":"portProtect","madvise":"portAdvise",
    "getuid":"portUid","geteuid":"portUid","getauxval":"portAux","sysconf":"portSysconf","syscall":"portSyscall",
    "prctl":"portPrctl","getpriority":"portPriority","setpriority":"portSetPriority","fcntl":"portFcntl",
    "ioctl":"portIoctl","fnmatch":"portFnmatch","statfs64":"portStatfs","poll":"portPoll","select":"portSelect",
    "getpwuid":"portGetPw","getpwuid_r":"portGetPwR","basename":"portBasename"})
PORT.update({"sigaction":"portAction","sigaltstack":"portSignalStack","raise":"portRaise","pipe":"portPipe",
             "flock":"portFlock","ptrace":"portTrace","process_vm_readv":"portProcessRead"})
ADAPTERS.update({n:"stream_"+n for n in "fclose fflush fileno feof ferror fgetc getc clearerr ftell ftello getwc fseek fseeko setbuf fputc ungetc fputwc ungetwc fgets fputs fread fwrite vfprintf fprintf fscanf".split()})
ADAPTERS.update({"ftello64":"stream_ftello","fseeko64":"stream_fseeko"})
ADAPTERS.update(PORT)
C_NAMES+=list(PORT)+"""pthread_join pthread_exit sched_yield clock exit strerror mkdir chmod
symlink utime freelocale uselocale iswlower_l strtoll_l strtoull_l strtold_l
setjmp longjmp""".split()
C_NAMES += """abort btowc isatty lrand48 srand48 setenv unsetenv towlower wctob
pthread_detach chdir iswalpha_l iswblank_l iswcntrl_l iswdigit_l iswprint_l iswpunct_l
iswspace_l iswupper_l iswxdigit_l towlower_l towupper_l strcoll_l strxfrm_l wcscoll_l wcsxfrm_l
sigaddset sigdelset sigfillset __strlen_chk""".split()
ADAPTERS.update({"sigaddset":"portSigAdd","sigdelset":"portSigDel","sigfillset":"portSigFill",
                 "__strlen_chk":"portCheckedStrlen"})
EXTRA_LIBC = {"sched_getaffinity":"nxGetAffinity","sched_setaffinity":"nxSetAffinity",
    "fchmodat":"nxFchmodAt","signal":"nxSignal","pthread_kill":"nxThreadKill","memalign":"nxMemalign","pthread_attr_getstack":"nxGetStack",
    "pthread_getattr_np":"nxGetThreadAttr","__cxa_thread_atexit_impl":"nxThreadAtExit",
    "openat":"nxOpenAt","unlinkat":"nxUnlinkAt","sem_timedwait":"gsTimedWait",
    "getegid":"portUid","gethostname":"nxHostName","getnameinfo":"nxNameInfo",
    "recvfrom":"nxRecvFrom","recvmsg":"nxRecvMsg","sendmsg":"nxSendMsg"}
C_NAMES += list(EXTRA_LIBC) + ["strtold","wcstold","swprintf","link","dup2","fchmod","readlink","utimes"]
ADAPTERS.update(EXTRA_LIBC)
C_NAMES.extend(["sendfile","uname"])
ADAPTERS["uname"]="guestUname"
ADAPTERS["sendfile"]="gfSendfile"
# Last libc imports of libil2cpp, libc++_shared and libswappywrapper (posix_tail.c).
POSIX_TAIL = {"localeconv":"nxLocaleConv","pthread_setname_np":"nxSetThreadName",
    "pthread_sigmask":"nxThreadSigmask","sigsuspend":"nxSigSuspend","fdopendir":"nxFdOpenDir",
    "pathconf":"nxPathConf","statvfs":"nxStatvfs","utimensat":"nxUtimensAt","futimens":"nxFutimens"}
C_NAMES += list(POSIX_TAIL)
ADAPTERS.update(POSIX_TAIL)
EGL_NAMES = """eglChooseConfig eglCreateContext eglCreatePbufferSurface eglCreateWindowSurface
eglDestroyContext eglDestroySurface eglGetConfigAttrib eglGetCurrentContext eglGetCurrentSurface
eglGetDisplay eglGetError eglGetProcAddress eglInitialize eglMakeCurrent eglQueryString
eglQuerySurface eglSurfaceAttrib eglSwapBuffers eglSwapInterval eglTerminate""".split()
PROVIDERS = {name: provider for provider, functions in (
    ("libEGL.so", EGL_NAMES), ("libandroid.so", MOBILE), ("libc.so", C_NAMES), ("libm.so", MATH_NAMES), ("libz.so", Z_NAMES), ("liblog.so", LOG_NAMES), ("libdl.so", DL_NAMES)
) for name in functions}
HOST = list(PROVIDERS)

def host_index(symbol, needed):
    name = symbol.removesuffix("@LIBC")
    if name in PROVIDERS and PROVIDERS[name] in needed:
        return HOST.index(name)
    return None

KINDS = {"R_AARCH64_GLOB_DAT","R_AARCH64_JUMP_SLOT","R_AARCH64_ABS64"}


def inspect(executable, path):
    def lines(option):
        return subprocess.check_output([executable,"-W",option,str(path)],text=True).splitlines()
    symbols = {}
    for row in lines("--dyn-syms"):
        cols = row.split()
        if len(cols)>=8 and cols[0].rstrip(":").isdigit():
            symbols[int(cols[0][:-1])] = (cols[7],cols[3],cols[4],cols[5],cols[6],int(cols[1],16))
    needs = [m[1] for row in lines("-d") if (m:=re.search(r"\(NEEDED\).*?\[(.*?)\]",row))]
    entries = []
    for row in lines("-r"):
        c = row.split()
        if len(c)<3 or not c[2].startswith("R_AARCH64_") or c[2]=="R_AARCH64_RELATIVE":
            continue
        if c[2] not in KINDS or len(c)<7 or c[-2] not in ("+","-"):
            raise ValueError(f"unrecognised relocation: {row}")
        entries.append((int(c[0],16),int(c[1],16)>>32,int(c[-1],16)*(1 if c[-2]=="+" else -1)))
    return symbols,needs,entries


def generate(apk,readelf,out):
    with open(apk,"rb") as f:
        if hashlib.file_digest(f,"sha256").hexdigest()!=DIGEST:
            raise ValueError("unexpected APK")
    with tempfile.TemporaryDirectory() as work, zipfile.ZipFile(apk) as z:
        modules=[]
        for name in MODULES:
            path=Path(work)/name
            path.write_bytes(z.read("lib/arm64-v8a/"+name))
            modules.append(inspect(readelf,path))
        # Include every packaged arm64 module in the dependency inventory, including
        # plugins outside the six modules staged by the Switch probe.
        inventory = {}
        for entry in sorted(z.namelist()):
            if not entry.startswith("lib/arm64-v8a/") or not entry.endswith(".so"):
                continue
            name = Path(entry).name
            if name in MODULES:
                symbols, needed, _ = modules[MODULES.index(name)]
            else:
                path = Path(work)/name
                path.write_bytes(z.read(entry))
                raw_symbols = subprocess.check_output([readelf,"-W","--dyn-syms",str(path)],text=True)
                dynamic = subprocess.check_output([readelf,"-Wd",str(path)],text=True)
                needed = re.findall(r"\(NEEDED\).*?\[(.*?)\]",dynamic)
            if name in MODULES:
                imports = sorted({symbol for symbol, _, _, _, section, _ in symbols.values() if section=="UND"})
            else:
                imports = sorted({row.split()[7] for row in raw_symbols.splitlines()
                                  if len(row.split()) >= 8 and row.split()[6]=="UND"})
            inventory[name] = {"staged": name in MODULES, "needed": needed, "declared_imports": imports}
        for item in inventory.values():
            item["external"] = sorted(set(item["needed"]) - inventory.keys())
    exports=[]
    for symbols,_,_ in modules:
        exports.append({name:value for name,typ,bind,vis,idx,value in symbols.values()
                        if idx.isdigit() and typ in ("FUNC","OBJECT") and bind in ("GLOBAL","WEAK")
                        and vis in ("DEFAULT","PROTECTED")})
    rows=[]
    report={}
    details={}
    for i,(symbols,needed,entries) in enumerate(modules):
        missing={}
        details[MODULES[i]] = {}
        counts={"self":0,"dependency":0,"host":0}
        for slot,index,add in entries:
            name,typ,bind,vis,idx,value=symbols[index]
            # Each dlopen group starts with the requesting object. Only direct,
            # unique dependencies and a small set of C ABI functions are used.
            # The packaged IL2CPP ELF defines its own linker end marker in .bss.
            end_marker=(MODULES[i]=="libil2cpp.so" and name=="end" and typ=="NOTYPE"
                        and idx=="23" and value==0x5e5f520 and not add)
            if idx.isdigit() and (typ in ("FUNC","OBJECT") or end_marker) and vis in ("DEFAULT","PROTECTED","HIDDEN"):
                provider=i
                counts["self"]+=1
            else:
                candidates=[j for j in range(len(modules)) if MODULES[j] in needed and name in exports[j]]
                if len(candidates)==1 and idx=="UND":
                    provider=candidates[0]
                    value=exports[provider][name]
                    counts["dependency"]+=1
                elif (idx=="UND" and add==0 and (host := host_index(name, needed)) is not None
                      and (typ==("OBJECT" if HOST[host] in STREAM_OBJECTS else "FUNC")
                           or (typ=="NOTYPE" and (name in MOBILE or name=="__cxa_thread_atexit_impl")))):
                    provider=len(modules)
                    value=host
                    counts["host"]+=1
                elif (idx=="UND" and bind=="WEAK" and not candidates and not add
                      and name=="_ZTH15gDeferredAction" and all(name not in group for group in exports)):
                    provider=len(modules)+1
                    value=0
                    counts["weak_null"]=counts.get("weak_null",0)+1
                else:
                    missing[name]=missing.get(name,0)+1
                    continue
            if provider==len(modules):
                details[MODULES[i]][name] = {
                    "library": PROVIDERS[HOST[value]],
                    "implementation": ADAPTERS.get(HOST[value],HOST[value]),
                }
            rows.append((i,provider,slot,value,add))
        report[MODULES[i]]={**counts,"still_pending":missing,"named_slots":len(entries)}
    header = ["/* Generated by tools/make_bindings.py for the pinned APK. */",
              "static const char *const names[] = {"+",".join(json.dumps(n) for n in MODULES)+"};",
              "static const uintptr_t host_functions[] = {"+",".join(("EGL_ADDRESS("+n+")" if n in EGL_NAMES else "(uintptr_t)&"+ADAPTERS.get(n,n)) for n in HOST)+"};",
              "static const char *const host_names[] = {"+",".join(json.dumps(n) for n in HOST)+"};",
              "static const char *const host_providers[] = {"+",".join(json.dumps(PROVIDERS[n]) for n in HOST)+"};",
              "static const Binding plan[] = {"]
    header.extend("    {%d,%d,0x%x,0x%x,%d}," % row for row in rows)
    (out/"source/binding_plan.inc").write_text("\n".join(header+["};",""]))
    # Slot offsets used to exercise the linked zlib functions through the Unity image.
    offsets = []
    for name in Z_NAMES:
        slots = [slot for owner, provider, slot, value, _ in rows
                 if MODULES[owner]=="libunity.so" and provider==len(modules) and value==HOST.index(name)]
        if len(slots) != 1:
            raise ValueError(f"expected a unique Unity slot for {name}")
        offsets.append(slots[0])
    (out/"source/zlib_slots.inc").write_text(
        "static const uint32_t z_slots[] = {" + ", ".join(map(hex, offsets)) + "};\n")
    platform_probes = ["dup", "read", "close", "lseek64", "clock_gettime", "gettimeofday", "getpagesize", "stdout", "inet_pton", "inet_ntop"]
    offsets = []
    for name in platform_probes:
        slots = [slot for owner, provider, slot, value, _ in rows
                 if MODULES[owner]=="libunity.so" and provider==len(modules) and value==HOST.index(name)]
        if not slots:
            raise ValueError(f"missing platform probe {name}")
        offsets.append(slots[0])
    (out/"source/platform_slots.inc").write_text(
        "static const uint32_t platform_slots[] = {" + ", ".join(map(hex, offsets)) + "};\n")
    stream_probes = ["fopen","fread","fseeko64","ftello64","fclose"]
    offsets = []
    for name in stream_probes:
        slots = [slot for owner, provider, slot, value, _ in rows
                 if MODULES[owner]=="libunity.so" and provider==len(modules) and value==HOST.index(name)]
        if not slots:
            raise ValueError(f"missing stream probe {name}")
        offsets.append(slots[0])
    (out/"source/stream_slots.inc").write_text(
        "static const uint32_t stream_slots[] = {" + ", ".join(map(hex, offsets)) + "};\n")
    checks = ["/* Generated tests for the pinned APK's Unity import slots. */",
              "static int check_math(FILE *log) {", "    unsigned passed = 0;"]
    for name, precision, args, expected in MATH_CASES:
        slots = [slot for owner, provider, slot, value, _ in rows
                 if MODULES[owner] == "libunity.so" and provider == len(modules)
                 and value == HOST.index(name)]
        if len(slots) != 1:
            raise ValueError(f"expected exactly one Unity slot for {name}: {slots}")
        signature = ", ".join([precision] * len(args))
        arguments = ", ".join(map(str, args))
        checks.extend([
            "    {",
            f"        {precision} (*fn)({signature});",
            f"        uint8_t *slot = address(&images[{MODULES.index('libunity.so')}], 0x{slots[0]:x}, sizeof(fn));",
            "        if (!slot) return 7;",
            "        memcpy(&fn, slot, sizeof(fn));",
            f"        if (fn != &{name}) return 8;",
            f'        fputs("MATH_ENTER {name}\\n", log);',
            "        fflush(log);",
            f"        {precision} (*volatile call)({signature}) = fn;",
            f"        double result = call({arguments});",
            f"        int ok = fabs(result - {expected}) <= 0.000001;",
            f'        fprintf(log, "MATH_RESULT {name} got=%.9g expected={expected} ok=%d\\n", result, ok);',
            "        if (!ok) return 9;",
            "        ++passed;",
            "    }",
        ])
    checks.extend(['    fprintf(log, "MATH_TEST_COMPLETE passed=%u\\n", passed);', "    return 0;", "}"])
    (out/"source/math_checks.inc").write_text("\n".join(checks) + "\n")
    # Bounded by the checksum of the APK checked by the launcher.
    evidence = ["/* Generated dependency evidence, not an execution trace. */"]
    lists=[]
    for i,mod in enumerate(MODULES):
        missing=report[mod]["still_pending"]
        slots=sum(missing.values())
        lists.append((len(missing),slots))
        evidence.append("static const char deps_%d[] =" % i)
        lines=[f"ELF_NEEDED module={mod} library={dep}" for dep in modules[i][1]]
        lines += [f"ELF_PENDING module={mod} symbol={symbol} slots={missing[symbol]}" for symbol in sorted(missing)]
        evidence.extend(json.dumps(line+"\n") for line in lines)
        evidence.append(";")
    evidence.append("static const Evidence evidence[] = {")
    evidence.extend("    {deps_%d,%d,%d}," % (i,n,slots) for i,(n,slots) in enumerate(lists))
    (out/"source/dependencies.inc").write_text("\n".join(evidence+["};",""]))
    (out/"results").mkdir(exist_ok=True)
    (out/"results/linked_imports.json").write_text(json.dumps(details,indent=2)+"\n")
    (out/"results/dependency_graph.json").write_text(json.dumps(inventory,indent=2)+"\n")
    (out/"results/bindings.json").write_text(json.dumps(report,indent=2)+"\n")


if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("apk")
    p.add_argument("--readelf",default="aarch64-none-elf-readelf")
    a=p.parse_args()
    generate(a.apk,a.readelf,Path(__file__).resolve().parents[1])

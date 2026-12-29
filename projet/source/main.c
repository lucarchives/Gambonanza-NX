#include <stdlib.h>
#include <malloc.h>
#include "diag.h"
#include <sys/stat.h>
#include <unistd.h>
#include <stdio.h>
#include <stdint.h>
#include <errno.h>
#include "stage.h"
#include "guest_files.h"
#include <string.h>
#ifdef __SWITCH__
#include <switch.h>
#include <EGL/egl.h>
typedef Sha256Context Digest;
#define digest_init sha256ContextCreate
#define digest_update sha256ContextUpdate
#define digest_finish(ctx,out) sha256ContextGetHash(ctx,out)
#else
#include <CommonCrypto/CommonDigest.h>
typedef CC_SHA256_CTX Digest;
#define digest_init CC_SHA256_Init
#define digest_update CC_SHA256_Update
#define digest_finish(ctx,out) CC_SHA256_Final(out,ctx)
#endif

#define EXPECTED "cbc7d2bbda4365407928c019d3fa0aeaed4ba9c11c4d8fbd385d25c161308db3"
#define BASE "sdmc:/switch/gambonanza/"
static unsigned char chunk[65536];

/* The full SHA-256 reads all 87 MB of game.apk. Once it has matched, a stamp
 * with the APK's size and mtime lets later launches skip it. */
#define STAMP BASE "apk.verified"
static int stamp_text(const char *path, char *out, size_t cap) {
    struct stat st;
    if (stat(path, &st)) return 0;
    snprintf(out, cap, "%s %lld %lld\n", EXPECTED, (long long)st.st_size, (long long)st.st_mtime);
    return 1;
}
static int stamp_matches(const char *path) {
    char want[160], have[160] = {0};
    if (!stamp_text(path, want, sizeof(want))) return 0;
    FILE *f = fopen(STAMP, "rb");
    if (!f) return 0;
    size_t n = fread(have, 1, sizeof(have) - 1, f);
    fclose(f);
    return n == strlen(want) && !memcmp(have, want, n);
}
static void stamp_write(const char *path) {
    char text[160];
    if (!stamp_text(path, text, sizeof(text))) return;
    FILE *f = fopen(STAMP, "wb");
    if (f) { fputs(text, f); fclose(f); }
}

static int inspect(FILE *log, const char *path) {
    if (stamp_matches(path)) {
        fputs("APK_MATCH cached (delete apk.verified to hash again)\n", log);
        stage_quick_start = 1;
        diag_mark(log, "apk_check");
        return stage_game(log, path);
    }
    FILE *apk = fopen(path, "rb");
    if (!apk) {
        fprintf(log, "OPEN_FAILED %s: %s\n", path, strerror(errno));
        return 1;
    }
    Digest ctx;
    digest_init(&ctx);
    size_t n;
    unsigned long long bytes = 0;
    while ((n = fread(chunk, 1, sizeof(chunk), apk)) > 0) {
        digest_update(&ctx, chunk, n);
        bytes += n;
    }
    if (ferror(apk)) {
        fprintf(log, "READ_FAILED at %llu: %s\n", bytes, strerror(errno));
        fclose(apk);
        return 1;
    }
    fclose(apk);
    unsigned char hash[32];
    char hex[65];
    digest_finish(&ctx, hash);
    for (size_t i = 0; i < sizeof(hash); ++i)
        snprintf(hex + 2*i, 3, "%02x", hash[i]);
    fprintf(log, "bytes=%llu sha256=%s\n", bytes, hex);
    if (strcmp(hex, EXPECTED)) {
        fprintf(log, "HASH_MISMATCH expected=%s\n", EXPECTED);
        return 2;
    }
    fputs("APK_MATCH\n", log);
    stamp_write(path);
    diag_mark(log, "apk_check");
    return stage_game(log, path);
}

#ifdef __SWITCH__
/* Release the text console before EGL acquires the default window. */
static void display_probe(FILE *log) {
    EGLDisplay display = EGL_NO_DISPLAY;
    EGLSurface surface = EGL_NO_SURFACE;
    EGLContext context = EGL_NO_CONTEXT;
    int initialized = 0, presented = 0;
    const char *step = "display";
    EGLint width = 0, height = 0, count = 0;
    EGLConfig config;
    const EGLint attributes[] = {
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE
    };
    const EGLint context_attributes[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
    unsigned char pixel[4] = {0};
    unsigned gl_error = 0;

    fputs("DISPLAY_PROBE_ENTER\n", log);
    fflush(log);
    consoleExit(NULL);
    step = "window-size";
    if (R_FAILED(nwindowSetDimensions(nwindowGetDefault(), 1280, 720))) goto done;
    display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (display == EGL_NO_DISPLAY) goto done;
    step = "initialize";
    if (!eglInitialize(display, NULL, NULL)) goto done;
    initialized = 1;
    step = "api";
    if (!eglBindAPI(EGL_OPENGL_ES_API)) goto done;
    step = "config";
    if (!eglChooseConfig(display, attributes, &config, 1, &count) || count != 1) goto done;
    step = "context";
    context = eglCreateContext(display, config, EGL_NO_CONTEXT, context_attributes);
    if (context == EGL_NO_CONTEXT) goto done;
    step = "surface";
    surface = eglCreateWindowSurface(display, config, (EGLNativeWindowType)nwindowGetDefault(), NULL);
    if (surface == EGL_NO_SURFACE) goto done;
    step = "current";
    if (!eglMakeCurrent(display, surface, surface, context)) goto done;
    step = "size";
    if (!eglQuerySurface(display, surface, EGL_WIDTH, &width) ||
        !eglQuerySurface(display, surface, EGL_HEIGHT, &height) || width <= 0 || height <= 0) {
        u32 w=0,h=0;
        if (R_FAILED(nwindowGetDimensions(nwindowGetDefault(), &w, &h)) || !w || !h) goto done;
        width=w; height=h;
    }
    step = "gles";
    void (*clear_color)(float,float,float,float) = (void *)eglGetProcAddress("glClearColor");
    void (*clear)(unsigned) = (void *)eglGetProcAddress("glClear");
    void (*read_pixels)(int,int,int,int,unsigned,unsigned,void *) = (void *)eglGetProcAddress("glReadPixels");
    unsigned (*get_error)(void) = (void *)eglGetProcAddress("glGetError");
    if (!clear_color || !clear || !read_pixels || !get_error) goto done;
    clear_color(0, 1, 1, 1);
    clear(0x4000); /* GL_COLOR_BUFFER_BIT */
    read_pixels(width / 2, height / 2, 1, 1, 0x1908, 0x1401, pixel); /* RGBA, unsigned byte */
    step = "pixel";
    gl_error = get_error();
    if (gl_error || pixel[0] || pixel[1] != 255 || pixel[2] != 255 || pixel[3] != 255) goto done;
    step = "swap";
    if (!eglSwapBuffers(display, surface)) goto done;
    presented = 1;
    svcSleepThread(500000000);
done:
    fprintf(log, "DISPLAY_PROBE stage=%s presented=%d size=%dx%d rgba=%u,%u,%u,%u gl=0x%x egl=0x%x\n",
            step, presented, width, height, pixel[0], pixel[1], pixel[2], pixel[3], gl_error, eglGetError());
    fflush(log);
    if (initialized) {
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (surface != EGL_NO_SURFACE) eglDestroySurface(display, surface);
        if (context != EGL_NO_CONTEXT) eglDestroyContext(display, context);
        eglTerminate(display);
    }
    consoleInit(NULL);
}
int main(void) {
    consoleInit(NULL);
    /* Loading boost: CPU at 1785 MHz while the libraries are inflated and
     * Unity starts (GPU throttled meanwhile); back to normal at the first
     * presented frame (relocate.c). */
    Result boost=appletSetCpuBoostMode(ApmCpuBoostMode_FastLoad);
    padConfigureInput(8, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeAny(&pad);
    puts("Gambonanza - verification du fichier game.apk...");
    consoleUpdate(NULL);
    {   /* An empty file switch/gambonanza/debug turns the detailed log on. */
        struct stat dbg;
        diag_verbose = !stat(BASE "debug", &dbg);
    }
    FILE *log = fopen(BASE "boot.log", "w");
    if (!log) {
        printf("Ouverture de boot.log impossible: %s\n", strerror(errno));
    } else {
        /* Fully buffered: diag_flush() writes at most every 200 ms while
         * booting; in game, every 10 s only in debug mode. The quiet mode
         * keeps 1 MB in memory (about 40 min of play) to spare the card. */
        setvbuf(log, NULL, _IOFBF, diag_verbose ? 1 << 16 : 1 << 20);
        fputs("Gambonanza NX 1.1.6-local7\n", log);
        fprintf(log, "LOG_MODE %s\n", diag_verbose ? "debug (flush every 10 s)" : "quiet (boot, + and - exit or crash only)");
        diag_mark(log, "start");
        fprintf(log, "CPU_BOOST fastload=0x%x\n", (unsigned)boost);
        {
            /* The game gets Unix paths ("/switch/gambonanza/..."): they must
             * resolve on the SD card, so the working directory is put there. */
            int cd=chdir("sdmc:/");
            struct stat st;
            int unix_ok=!stat("/switch/gambonanza/game.apk",&st);
            fprintf(log,"UNIX_PATHS chdir=%d stat=%d\n",cd,unix_ok);
            /* IL2CPP's Boehm GC stops threads with signals: port_signals.c
             * delivers them at safe points, so collections run. Escape hatch:
             * an empty file switch/gambonanza/gc_off turns them off again. */
            struct stat off;
            if (!stat("/switch/gambonanza/gc_off",&off)) {
                setenv("GC_DONT_GC","1",1);
                fputs("GC_DONT_GC set (gc_off present)\n",log);
            } else fputs("GC enabled (signals at safe points)\n",log);
        }
        padUpdate(&pad);
        /* The display self-test costs a GPU start-up and half a second:
         * it runs only when L is held at launch. */
        if (padGetButtons(&pad) & HidNpadButton_L) display_probe(log);
        else fputs("DISPLAY_PROBE skipped (hold L to run it)\n", log);
        puts("Chargement de game.apk...");
        consoleUpdate(NULL);
        consoleExit(NULL);
        {
            /* /proc/cpuinfo, /proc/meminfo, /sys/devices/system/cpu for Unity. */
            u64 total = 0, used = 0;
            svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
            svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
            /* libnx takes the whole heap at start-up, so "used" is nearly
             * everything: what the game can still get is the free heap. */
            struct mallinfo mi = mallinfo();
            u64 avail = (u64)mi.fordblks + (total > used ? total - used : 0);
            if (avail < (total >> 2)) avail = total * 3 / 4;
            gf_sys_init(total, avail);
            fprintf(log, "SYS_FILES cores=3 total_mb=%llu free_mb=%llu\n",
                    (unsigned long long)(total >> 20), (unsigned long long)(avail >> 20));
        }
        diag_mark(log, "inspect");
        int result = inspect(log, BASE "game.apk");
        consoleInit(NULL);
        if (fclose(log) != 0)
            printf("Erreur ecriture boot.log: %s\n", strerror(errno));
        printf("Diagnostic %d. Voir /switch/gambonanza/boot.log\n", result);
    }
    puts("Bouton + pour quitter.");
    while (appletMainLoop()) {
        padUpdate(&pad);
        if (padGetButtonsDown(&pad) & HidNpadButton_Plus) break;
        consoleUpdate(NULL);
    }
    consoleExit(NULL);
    return 0;
}
#else
int main(int argc, char **argv) {
    return argc == 2 ? inspect(stdout, argv[1]) : 64;
}
#endif

#pragma once
#include "final_imports.h"
#include <stdarg.h>
#include <wchar.h>
#include <sys/types.h>
static int stream_fclose(FILE *s) { return fclose(portStream(s)); }
static int stream_fflush(FILE *s) { return fflush(portStream(s)); }
static int stream_fileno(FILE *s) { return fileno(portStream(s)); }
static int stream_feof(FILE *s) { return feof(portStream(s)); }
static int stream_ferror(FILE *s) { return ferror(portStream(s)); }
static int stream_fgetc(FILE *s) { return fgetc(portStream(s)); }
static int stream_getc(FILE *s) { return getc(portStream(s)); }
static void stream_clearerr(FILE *s) { clearerr(portStream(s)); }
static long stream_ftell(FILE *s) { return ftell(portStream(s)); }
static off_t stream_ftello(FILE *s) { return ftello(portStream(s)); }
static wint_t stream_getwc(FILE *s) { return getwc(portStream(s)); }
static int stream_fseek(FILE *s,long n,int mode) { return fseek(portStream(s), n, mode); }
static int stream_fseeko(FILE *s,off_t n,int mode) { return fseeko(portStream(s), n, mode); }
static void stream_setbuf(FILE *s,char *b) { setbuf(portStream(s), b); }
static int stream_fputc(int c,FILE *s) { return fputc(c, portStream(s)); }
static int stream_ungetc(int c,FILE *s) { return ungetc(c, portStream(s)); }
static wint_t stream_fputwc(wchar_t c,FILE *s) { return fputwc(c, portStream(s)); }
static wint_t stream_ungetwc(wint_t c,FILE *s) { return ungetwc(c, portStream(s)); }
static char * stream_fgets(char *buf,int n,FILE *s) { return fgets(buf, n, portStream(s)); }
static int stream_fputs(const char *buf,FILE *s) { return fputs(buf, portStream(s)); }
static size_t stream_fread(void *buf,size_t size,size_t n,FILE *s) { return fread(buf, size, n, portStream(s)); }
static size_t stream_fwrite(const void *buf,size_t size,size_t n,FILE *s) { return fwrite(buf, size, n, portStream(s)); }
static int stream_vfprintf(FILE *s,const char *fmt,va_list args) { return vfprintf(portStream(s), fmt, args); }
static int stream_fprintf(FILE *s,const char *fmt,...) {
    va_list ap; va_start(ap,fmt);
    int rc=vfprintf(portStream(s),fmt,ap);
    va_end(ap); return rc;
}
static int stream_fscanf(FILE *s,const char *fmt,...) {
    va_list ap; va_start(ap,fmt);
    int rc=vfscanf(portStream(s),fmt,ap);
    va_end(ap); return rc;
}

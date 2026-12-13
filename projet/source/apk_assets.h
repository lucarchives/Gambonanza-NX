#pragma once
#include <stdio.h>
int mount_apk_assets(const char *path);
void *apk_asset_manager(void);
void *apk_asset_symbol(const char *name);
int verify_apk_assets(FILE *log);
#include <sys/types.h>
int apk_is_path(const char *path);
int apk_open_fd(void);
ssize_t guest_read_at(int fd,void *buffer,size_t size,off_t offset);
char *apk_asset_text(const char *name);

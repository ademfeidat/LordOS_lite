#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "install/mbr_grub_manifest.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int checks,failures;
#define T(x) do{checks++;if(!(x)){failures++;printf("FAIL %d: %s\n",__LINE__,#x);}}while(0)
static const char good[]=
"format=1\n"
"audit_run=44364764781\n"
"audit_commit=08c4edec2789621eea074a05059d54e89c6f4f84\n"
"audit_artifact=14455798492\n"
"debian_suite=trixie\n"
"architecture=amd64\n"
"grub_package_version=2.12-9+deb13u2\n"
"grub_install_sha256=3ba6798ca720c6e1b574eb7227b59da586587111c253d3af566cab3f5233daa5\n"
"grub_bios_setup_sha256=083fc5c0f9d45b3ff807bb854696333121950ba030c48f61161b0e51fa42297c\n"
"i386_pc_modules_sha256=e280476c764ae75f06cd50604534de5f96b8334c51a61ef1d6c9e5cb24484b38\n"
"logical_sector_size=512\n"
"write_offset_bytes=0\n"
"write_length_bytes=58880\n"
"write_last_lba=114\n";
static int parse(const char *s,MgmManifest *m) {
    char p[]="/tmp/lordos-grub-manifest-XXXXXX";
    int fd=mkstemp(p); if(fd<0)return -99;
    unlink(p); size_t n=strlen(s); int ok=write(fd,s,n)==(ssize_t)n;
    lseek(fd,0,SEEK_SET); int r=ok?mbr_grub_manifest_parse_fd(fd,m):-98; close(fd); return r;
}
int main(void) {
    MgmManifest m;
    T(parse(good,&m)==MGM_OK);
    T(!strcmp(m.grub_package_version,"2.12-9+deb13u2"));
    T(m.logical_sector_size==512 && m.write_offset_bytes==0);
    T(m.write_length_bytes==58880 && m.write_last_lba==114);
    T(strlen(m.manifest_sha256)==64);
    T(parse("format=1\n",&m)==MGM_INVALID);
    char bad[sizeof good]; memcpy(bad,good,sizeof good);
    char *p=strstr(bad,"write_last_lba=114"); if(p) memcpy(p,"write_last_lba=115",18);
    T(parse(bad,&m)==MGM_INVALID);
    memcpy(bad,good,sizeof good); p=strstr(bad,"write_offset_bytes=0");
    if(p) memcpy(p,"write_offset_bytes=1",20);
    T(parse(bad,&m)==MGM_INVALID);
    memcpy(bad,good,sizeof good); p=strstr(bad,"architecture=amd64");
    if(p) memcpy(p,"architecture=arm64",18);
    T(parse(bad,&m)==MGM_UNSUPPORTED);
    memcpy(bad,good,sizeof good); p=strstr(bad,"grub_install_sha256=");
    if(p) p[20]='Z';
    T(parse(bad,&m)==MGM_UNSUPPORTED);
    printf("%d checks, %d failures\n",checks,failures);
    return failures?1:0;
}

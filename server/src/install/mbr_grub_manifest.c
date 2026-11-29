#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#define _FILE_OFFSET_BITS 64
#include "mbr_grub_manifest.h"
#include "../pkg/crypto.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define MGM_MAX_BYTES 2048

static int hex64(const char *s) {
    if (!s || strlen(s) != 64) return 0;
    for (unsigned i=0;i<64;i++)
        if (!((s[i]>='0'&&s[i]<='9')||(s[i]>='a'&&s[i]<='f'))) return 0;
    return 1;
}
static int hex40(const char *s) {
    if (!s || strlen(s) != 40) return 0;
    for (unsigned i=0;i<40;i++)
        if (!((s[i]>='0'&&s[i]<='9')||(s[i]>='a'&&s[i]<='f'))) return 0;
    return 1;
}
static int decimal(const char *s, uint64_t *out) {
    if (!s || !*s || !out) return 0;
    uint64_t v=0;
    for (;*s;s++) {
        if (*s<'0'||*s>'9') return 0;
        unsigned d=(unsigned)(*s-'0');
        if (v>(UINT64_MAX-d)/10) return 0;
        v=v*10+d;
    }
    *out=v; return 1;
}
static int version_valid(const char *s) {
    if (!s || !*s || strlen(s)>=32) return 0;
    for (;*s;s++) if (!((*s>='0'&&*s<='9')||(*s>='a'&&*s<='z')||
                        (*s>='A'&&*s<='Z')||*s=='.'||*s=='+'||*s=='-'||*s=='~'))
        return 0;
    return 1;
}
static int read_all(int fd, char buf[MGM_MAX_BYTES+1], size_t *length) {
    struct stat st;
    if (fstat(fd,&st) || !S_ISREG(st.st_mode) || st.st_size<=0 ||
        st.st_size>MGM_MAX_BYTES) return 0;
    size_t used=0;
    while (used<(size_t)st.st_size) {
        ssize_t n=pread(fd,buf+used,(size_t)st.st_size-used,(off_t)used);
        if (n<0 && errno==EINTR) continue;
        if (n<=0) return 0;
        used+=(size_t)n;
    }
    char extra;
    ssize_t n;
    do { n=pread(fd,&extra,1,(off_t)used); } while(n<0&&errno==EINTR);
    if (n!=0) return 0;
    buf[used]=0; *length=used; return 1;
}
MgmResult mbr_grub_manifest_parse_fd(int fd,MgmManifest *out) {
    if(fd<0||!out) return MGM_INVALID;
    char buf[MGM_MAX_BYTES+1]; size_t length=0;
    if(!read_all(fd,buf,&length)) return MGM_IO;
    MgmManifest m; memset(&m,0,sizeof m);
    char *values[14]; const char *keys[14]={
        "format","audit_run","audit_commit","audit_artifact","debian_suite",
        "architecture","grub_package_version","grub_install_sha256",
        "grub_bios_setup_sha256","i386_pc_modules_sha256","logical_sector_size",
        "write_offset_bytes","write_length_bytes","write_last_lba"
    };
    char *line=buf;
    for(unsigned i=0;i<14;i++) {
        char *end=strchr(line,'\n');
        if(!end) return MGM_INVALID;
        *end=0;
        char *eq=strchr(line,'=');
        if(!eq) return MGM_INVALID;
        *eq=0;
        if(strcmp(line,keys[i]) || !eq[1]) return MGM_INVALID;
        values[i]=eq+1;
        line=end+1;
    }
    if(line!=buf+length || strcmp(values[0],"1") ||
       !decimal(values[1],&(uint64_t){0}) || !hex40(values[2]) ||
       !decimal(values[3],&(uint64_t){0}) || strcmp(values[4],"trixie") ||
       strcmp(values[5],"amd64") || !version_valid(values[6]) ||
       !hex64(values[7]) || !hex64(values[8]) || !hex64(values[9]))
        return MGM_UNSUPPORTED;
    uint64_t sector=0,offset=0,bytes=0,last=0;
    if(!decimal(values[10],&sector)||!decimal(values[11],&offset)||
       !decimal(values[12],&bytes)||!decimal(values[13],&last)||
       sector!=512||offset!=0||bytes<1024||bytes>16*1024*1024||
       bytes>UINT64_MAX-(sector-1) || last!=(bytes+sector-1)/sector-1)
        return MGM_INVALID;
    memcpy(m.grub_package_version,values[6],strlen(values[6])+1);
    memcpy(m.grub_install_sha256,values[7],65);
    memcpy(m.grub_bios_setup_sha256,values[8],65);
    memcpy(m.modules_sha256,values[9],65);
    m.logical_sector_size=(uint32_t)sector;
    m.write_offset_bytes=offset; m.write_length_bytes=bytes; m.write_last_lba=last;
    uint8_t digest[32]; sha256(buf,length,digest); hex_encode(digest,32,m.manifest_sha256);
    *out=m; return MGM_OK;
}
MgmResult mbr_grub_manifest_load_at(int dir_fd,const char *name,MgmManifest *out) {
    if(dir_fd<0||!name||!*name||strchr(name,'/')||!out) return MGM_INVALID;
    int fd=openat(dir_fd,name,O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
    if(fd<0) return MGM_IO;
    struct stat before,after;
    MgmResult r=MGM_UNTRUSTED;
    if(fstat(fd,&before)==0 && S_ISREG(before.st_mode) && before.st_nlink==1 &&
       before.st_uid==0 && (before.st_mode&07777)==0644) {
        r=mbr_grub_manifest_parse_fd(fd,out);
        if(r==MGM_OK && (fstat(fd,&after)!=0 || before.st_dev!=after.st_dev ||
           before.st_ino!=after.st_ino || before.st_size!=after.st_size ||
           before.st_mtime!=after.st_mtime || before.st_ctime!=after.st_ctime))
            r=MGM_UNTRUSTED;
    }
    close(fd); return r;
}

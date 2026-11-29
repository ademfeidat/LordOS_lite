/* mbr_grub_manifest.h — strict reader for the audited BIOS GRUB write-set manifest. */
#ifndef LORD_MBR_GRUB_MANIFEST_H
#define LORD_MBR_GRUB_MANIFEST_H

#include <stdint.h>

typedef struct {
    char grub_package_version[32];
    char grub_install_sha256[65];
    char grub_bios_setup_sha256[65];
    char modules_sha256[65];
    uint32_t logical_sector_size;
    uint64_t write_offset_bytes;
    uint64_t write_length_bytes;
    uint64_t write_last_lba;
    char manifest_sha256[65];
} MgmManifest;

typedef enum {
    MGM_OK = 0,
    MGM_INVALID = -1,
    MGM_IO = -2,
    MGM_UNTRUSTED = -3,
    MGM_UNSUPPORTED = -4
} MgmResult;

/* Parse a bounded, already-open regular file. Intended for unit tests and for
 * callers that have independently established file provenance. */
MgmResult mbr_grub_manifest_parse_fd(int fd, MgmManifest *out);

/* Production loader: opens name relative to dir_fd without following symlinks,
 * and requires a root-owned, single-link, mode-0644 regular file. The caller
 * must open the trusted manifest directory without following symlinks. */
MgmResult mbr_grub_manifest_load_at(int dir_fd, const char *name,
                                    MgmManifest *out);

#endif

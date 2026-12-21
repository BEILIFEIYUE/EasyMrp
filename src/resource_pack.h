#ifndef EASYMRP_RESOURCE_PACK_H
#define EASYMRP_RESOURCE_PACK_H

#include <stdbool.h>
#include <stddef.h>

typedef struct ResourcePackStatus {
    bool extracted;     /* true when the archive was extracted on this call */
    int verified_files; /* files matching size and CRC32 after the call */
    int total_files;
    char detail[192];
} ResourcePackStatus;

/* Check the minimum VMRP Mythroad files in data_root.  If any are missing or
 * damaged, extract every file from zip_path over the existing copy and verify
 * again.  Identical archive payloads are stored once and materialized for
 * each original filename as a hard link (copy fallback).  A real "mythroad" directory is used by the guest (CWD is its
 * parent); no self-link or alias is ever created.  User .mrp files in
 * data_root are never removed or overwritten. */
bool resource_pack_prepare(const char *zip_path, const char *data_root, ResourcePackStatus *status);

/* v1.1.0 created /home/Mythroad with a recursive mythroad -> . link.
 * v1.1.1 uses the real /home/mythroad directory, removes the old link, and
 * renames the legacy folder when the new one does not exist yet.  Safe to
 * call on every startup; paths other than /home/mythroad are left alone. */
void resource_pack_migrate_legacy(const char *data_root);

#endif

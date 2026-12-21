#ifndef EASYMRP_PROGRAM_DATA_H
#define EASYMRP_PROGRAM_DATA_H

#include <stdbool.h>

/* Track directories/files newly created by a running MRP.  They stay in the
 * Myshroad data root exactly where the MRP wrote them, so records survive
 * exiting the game; a small per-program manifest under GIZLET_SAVE_DIR is
 * used only to delete those creations when the game itself is deleted. */
void program_data_begin(const char *data_root, const char *save_dir,
                        const char *program_rel_path);
void program_data_commit(void);
void program_data_cancel(void);
bool program_data_delete_for(const char *data_root, const char *save_dir,
                             const char *program_rel_path);

#endif

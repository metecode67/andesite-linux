/* File operations of Andesite Files, without any user interface.
 *
 * Promises, tested in test-ops.c:
 *  - A source is removed only after its complete copy is on the disk.
 *  - Nothing existing is replaced unless the conflict callback said so.
 *  - Unfinished files never carry the final name and are removed on error or cancel.
 *  - Symbolic links are never followed when copying, deleting or trashing.
 */
#pragma once
#include <gio/gio.h>

G_BEGIN_DECLS

typedef enum { OP_COPY, OP_MOVE, OP_TRASH, OP_DELETE, OP_RESTORE } OpKind;

typedef enum {
  CONFLICT_CANCEL,
  CONFLICT_SKIP,
  CONFLICT_REPLACE,    /* files: replace; two directories: merge */
  CONFLICT_KEEP_BOTH,
} ConflictAnswer;

typedef enum { TROUBLE_CANCEL, TROUBLE_SKIP, TROUBLE_RETRY } TroubleAnswer;

typedef struct {
  char *from;          /* where it was; for OP_RESTORE and OP_TRASH see below */
  char *to;            /* where it is now; in the trash: the path below files/ */
} OpResult;

typedef struct {
  guint64 bytes_done, bytes_total;
  guint64 items_done, items_total;
  char    current[256];   /* name being worked on, valid UTF-8 */
} OpProgress;

typedef struct _FileOp FileOp;

/* The callbacks run in the worker thread and may block it. NULL: conflicts
 * and troubles cancel the operation. `all` is an out parameter: use this
 * answer for the rest of the operation. */
typedef ConflictAnswer (*OpConflictFunc)(FileOp *op, const char *source, const char *target, gboolean both_dirs,
                                         gboolean can_replace, gboolean *all, gpointer data);
typedef TroubleAnswer (*OpTroubleFunc)(FileOp *op, const char *path, const GError *error, gboolean *all, gpointer data);

FileOp *file_op_new(OpKind kind, const char *const *paths, const char *dest_dir);
/* One explicit pair, such as undoing a move or a rename. */
FileOp *file_op_new_pairs(OpKind kind, GPtrArray *results /* of OpResult */, gboolean reverse);
void    file_op_free(FileOp *op);
void    file_op_set_callbacks(FileOp *op, OpConflictFunc conflict, OpTroubleFunc trouble, gpointer data);
OpKind  file_op_get_kind(FileOp *op);
const char *file_op_get_dest(FileOp *op);
guint   file_op_get_count(FileOp *op);
char  **file_op_dup_paths(FileOp *op);   /* the sources */

/* Blocks. FALSE with an error when something was not done; skipped items are not
 * an error. G_IO_ERROR_CANCELLED after cancellation. */
gboolean file_op_run(FileOp *op, GCancellable *cancellable, GError **error);
void     file_op_get_progress(FileOp *op, OpProgress *progress);   /* from any thread */

/* Top-level items that were completely done and can be undone; for OP_TRASH `to` is
 * the path in the trash. Valid after file_op_run. */
GPtrArray *file_op_get_results(FileOp *op);
/* Items the user chose to skip, or that failed and were skipped. */
guint      file_op_get_skipped(FileOp *op);

/* Rename in place, never replacing anything. Returns the new path. */
char *ops_rename(const char *path, const char *new_name, GError **error);
/* Create an empty directory or file with a free name based on `name`. */
char *ops_create(const char *dir, const char *name, gboolean directory, GError **error);
/* "a.txt" -> "a (2).txt", the first that does not exist in dir. */
char *ops_free_name(const char *dir, const char *name);
/* NULL, or why this cannot be a file name. */
const char *ops_name_problem(const char *name);

/* --- Trash (freedesktop.org specification 1.0) --- */

typedef struct {
  char  *path;          /* the item below files/ */
  char  *original;      /* absolute path it came from */
  gint64 deleted;       /* unix time, 0 if unknown */
} TrashItem;
void       trash_item_free(TrashItem *item);
GPtrArray *trash_list(void);                      /* of TrashItem, all trash directories */
char     **trash_dirs(void);                      /* existing trash directories */
gboolean   trash_path_is_inside(const char *path);
/* Does the item's displayed name contain `query`, ignoring case and Unicode form? */
gboolean   trash_item_matches(const TrashItem *item, const char *query);
/* The .trashinfo that belongs to an item in the trash, or NULL. */
char      *trash_info_path(const char *trashed);
/* Where an item in the trash came from, or NULL. */
char      *trash_original_path(const char *trashed);

G_END_DECLS

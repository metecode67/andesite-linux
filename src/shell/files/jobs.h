/* Running file operations: worker threads, questions, progress, undo. */
#pragma once
#include <adwaita.h>
#include "ops.h"

#define FILES_TYPE_JOB (files_job_get_type())
G_DECLARE_FINAL_TYPE(FilesJob, files_job, FILES, JOB, GObject)

/* `results` is valid during the call only. */
typedef void (*FilesJobDone)(gboolean ok, GPtrArray *results, gpointer user_data);

/* Takes over op. `parent` is any widget of the window that questions belong to. */
void files_job_start(GtkWidget *parent, FileOp *op, gboolean undoable, FilesJobDone done, gpointer user_data);
void files_jobs_trash(GtkWidget *parent, const char *const *paths);
/* Asks first. */
void files_jobs_delete(GtkWidget *parent, const char *const *paths);
void files_jobs_empty_trash(GtkWidget *parent);

/* Archives and similar work: only a title and a cancellable. */
FilesJob *files_job_begin(const char *title, GCancellable *cancellable);
void      files_job_end(FilesJob *job);

/* GListModel of FilesJob, running for longer than a moment. */
GListModel *files_jobs(void);
const char *files_job_title(FilesJob *job);
char       *files_job_detail(FilesJob *job);
double      files_job_fraction(FilesJob *job);   /* negative: unknown */
void        files_job_cancel(FilesJob *job);

/* Remember something that ops.c did directly. */
void     files_undo_push_rename(const char *from, const char *to);
void     files_undo_push_created(const char *path);
gboolean files_undo_available(void);
void     files_undo(GtkWidget *parent);

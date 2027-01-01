#ifndef ZSHARP_RUNTIME_REPORT_H
#define ZSHARP_RUNTIME_REPORT_H

void zsharp_runtime_report_begin(const char *project_id, const char *entry);
void zsharp_runtime_report_end(const char *error);
void zsharp_runtime_report_write(const char *project_id, const char *entry,
                                const char *error);

#endif

#ifndef CPAPER_H
#define CPAPER_H

#ifdef __cplusplus
extern "C" {
#endif

#define CPAPER_VERSION "1.1.3-clop.1"

int cpaper_compress_file(const char* in_path,
                       const char* out_path,
                       const int* option_ids,
                       const int* option_values,
                       int option_count,
                       const char* password);

unsigned char* cpaper_compress_buffer(const unsigned char* in_data,
                                    unsigned long in_size,
                                    const int* option_ids,
                                    const int* option_values,
                                    int option_count,
                                    const char* password,
                                    unsigned long* out_size,
                                    int* out_status);

typedef int (*cpaper_progress_fn)(void* user_data, int stage, int done, int total);

int cpaper_compress_file_with_progress(const char* in_path,
                                     const char* out_path,
                                     const int* option_ids,
                                     const int* option_values,
                                     int option_count,
                                     const char* password,
                                     cpaper_progress_fn progress,
                                     void* user_data);

unsigned char* cpaper_compress_buffer_with_progress(const unsigned char* in_data,
                                                  unsigned long in_size,
                                                  const int* option_ids,
                                                  const int* option_values,
                                                  int option_count,
                                                  const char* password,
                                                  unsigned long* out_size,
                                                  int* out_status,
                                                  cpaper_progress_fn progress,
                                                  void* user_data);

void cpaper_free(unsigned char* buffer);

const char* cpaper_last_error(void);

const char* cpaper_version(void);

#ifdef __cplusplus
}
#endif

#endif

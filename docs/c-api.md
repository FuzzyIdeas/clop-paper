# C API

`libcloppaper` exposes the engine as a small, stable C ABI for embedding in any language that can call C. The shared library exports only the functions below. `make build` builds it into `sdk/native/lib/libcloppaper.dylib`.

## The surface

```c
#include "cpaper.h"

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
```

- `cpaper_compress_file` reads one path and writes another. It returns 0 on success, 2 when the document is signed and was saved with its signature intact, and 1 on failure.
- `cpaper_compress_buffer` does the same in memory, with the same values in `out_status`. The caller owns the returned buffer and releases it with `cpaper_free`. A null return means failure.
- `cpaper_last_error` describes the most recent failure.
- `cpaper_version` returns the engine version string.
- `password` may be `NULL` for unencrypted input.
- The `_with_progress` variants take a callback, described below. With a `NULL` callback they behave exactly like the plain functions.

## Progress and cancellation

The callback runs on the thread that called the function. It is called at the start of every stage with `done` set to 0, after every page of the stages that work page by page, and once with stage 11 at the end. A stage that the options turn off is still reported once, so every run reports the same stages.

| stage | constant | `total` |
|---|---|---|
| 1 | `CPAPER_STAGE_PREPARE` | 0 |
| 2 | `CPAPER_STAGE_RASTERIZE` | pages |
| 3 | `CPAPER_STAGE_ANNOTATIONS` | pages |
| 4 | `CPAPER_STAGE_CLEANUP` | 0 |
| 5 | `CPAPER_STAGE_IMAGES` | pages |
| 6 | `CPAPER_STAGE_MRC` | pages |
| 7 | `CPAPER_STAGE_FONTS` | 0 |
| 8 | `CPAPER_STAGE_COLOR` | 0 |
| 9 | `CPAPER_STAGE_STREAMS` | 0 |
| 10 | `CPAPER_STAGE_DEDUP` | 0 |
| 11 | `CPAPER_STAGE_DONE` | 1 |

Return 0 from the callback to go on. Any other value stops the work at the next page or stage boundary: `cpaper_compress_file_with_progress` then returns 3, `cpaper_compress_buffer_with_progress` returns `NULL` and sets `out_status` to 3, nothing is written, and `cpaper_last_error` says `cancelled`. Images that are already being encoded when the request arrives are finished first, so stopping can take as long as one page.

The engine API underneath is `ClopPaper_SetProgressCallback(opts, callback, user_data)` in `fpdf_compress.h`, with `ClopPaper_Execute` returning `CPAPER_EXEC_CANCELLED` (3); a cancelled document is partly rewritten and must not be saved. The `clop-paper` binary prints the same reports to stderr when it gets the argument `progress`, one line each: `PROGRESS <stage> <done> <total>`.

## A complete example

```c
#include <stdio.h>
#include "cpaper.h"

int main(void) {
  const int ids[]  = {2, 1};    /* 2 = image quality, 1 = max dpi */
  const int vals[] = {50, 150}; /* the medium preset's core values */

  int rc = cpaper_compress_file("in.pdf", "out.pdf", ids, vals, 2, NULL);
  if (rc == 1) {
    fprintf(stderr, "compress failed: %s\n", cpaper_last_error());
    return 1;
  }
  printf("compressed with engine %s\n", cpaper_version());
  return 0;
}
```

Compile and run it from the repository, after `make build`:

```bash
clang demo.c -I sdk/native -L sdk/native/lib -lcloppaper \
  -Wl,-rpath,@executable_path/sdk/native/lib -o demo
./demo
```

## Options as id and value pairs

Options are passed as two arrays, one with the ids and one with the values. The CLI and the Node SDK use the same pairs. There are two ways to look them up:

1. The function `buildPaperTokens` of the Node SDK turns an options object into `id=value` pairs:

   ```bash
   npm run build
   node -e "import('clop-paper').then(m => console.log(m.buildPaperTokens(m.CLOP_PAPER_PRESETS.medium)))"
   ```

2. The header `core/include/fpdf_compress.h` defines every id.

## Differences from the CLI and the SDK

The library keeps the signatures of signed documents valid and refuses to rasterize pages with text. It doesn't pack the output with qpdf, and it doesn't compare the output with the input, so the caller has to check that the result is smaller.

The library also runs inside the calling process. For files from strangers, run the `clop-paper` worker instead, as the Node SDK does, so that a damaged file can only crash the worker. The rules that the SDK follows are in [guarantees.md](guarantees.md).

# Building

## The Node parts

The SDK, the CLI and the tests need Node 22 and nothing else:

```bash
npm ci
make check        # typecheck, lint, unit tests, version lock
```

The tests that need the engine are skipped until it is built.

Two TypeScript compilers are installed on purpose. The build compiles with
TypeScript 7 through the `tsc7` npm alias, while `typescript` stays on 6
because `typescript-eslint` does not accept 7 yet. Once it does, the alias can
be dropped.

## The native engine

The engine compiles into a pinned Google PDFium checkout as extra files of the
`fpdfsdk` source set:

- `fpdf_compress.cpp`: the engine.
- `paper_content_stream.cc`: content stream compaction, crop patching, Flate
  compression on several threads and PNG predictors.
- `paper_mrc.cc`: images of text as layers.
- `paper_type1_wrap.cc` and `paper_jbig2_wrap.cc`: Type 1 and JBIG2 helpers.

They use the libraries in `core/third_party`. The file `paper_jpegli_wrap.cc` is
compiled separately, because it needs jpegli's headers instead of PDFium's
libjpeg-turbo.

The pinned revision is `PDFIUM_PIN` in `core/build/apply-tree.sh`.

1. Bootstrap the checkout once. It takes around 10 GB with its dependencies,
   and it needs Google's depot_tools on PATH.

   ```bash
   mkdir -p core/build/gsrc && cd core/build/gsrc
   gclient config --unmanaged https://pdfium.googlesource.com/pdfium.git
   gclient sync --revision pdfium@<PDFIUM_PIN> -D
   ```

2. Run `make build`. It runs these scripts:

   - `core/build/build-jpegli-mac.sh` downloads and builds jpegli and Highway
     into `core/third_party/jpegli`.
   - `cli/build-qpdf.sh` downloads and builds qpdf into `cli/prebuilt`. It needs
     the static libjpeg-turbo from `brew install jpeg-turbo`.
   - `core/build/apply-tree.sh` resets the patched files of the checkout, copies
     `core/patches`, the engine and the third-party libraries into it, and
     builds `libpdfium.a`. The build leaves out V8, since a compressor needs no
     JavaScript engine.
   - `core/build/build-native.sh` links the worker (`cli/prebuilt/clop-paper`)
     and `clop-paper-render`, which the tests use to draw pages.
   - `sdk/native/build-dylib.sh` builds `libcloppaper.dylib`, which exports only
     the functions listed in `sdk/native/cpaper.syms`.

If gn's `exec_script` fails with a pyexpat error, point PATH at a working
`python3`, such as Xcode's `/usr/bin/python3`.

After a change to the worker or to the jpegli wrapper alone, running
`core/build/build-native.sh` is enough.

### Intel Macs

`make build-x64` builds for x86_64, on an Intel Mac or on Apple Silicon. It
writes its results to `x64` folders next to the arm64 ones. `make universal`
builds both and joins the workers into `cli/prebuilt/universal/clop-paper`.

The x64 build turns off lld, because it links nasm for the host and Chromium's
lld can't read the `.tbd` files of recent macOS SDKs.

### What's in core/patches

Full copies of PDFium files, changed on top of the pinned revision:

- `core/fxcodec/flate/flatemodule.cpp`: Flate encoding at zlib level 9.
- `core/fxcodec/fax/*`, `core/fxcodec/jpeg/*`: the fax and JPEG encoders on all
  platforms instead of only Windows, with more JPEG options.
- `core/fxcodec/jpx/*`: JPEG 2000 decoding on several threads.
- `core/fpdfapi/edit/cpdf_creator.*`: fixes for incremental saves and for
  encryption dictionaries stored in the trailer.
- `core/fpdfapi/edit/cpdf_pagecontentgenerator.*`, `cpdf_pagecontentmanager.*`,
  `core/fpdfapi/page/cpdf_pageobjectholder.*`, `cpdf_form.*`: a single content
  stream for each rewritten page, and checks before resources are pruned.
- `core/fpdfapi/page/cpdf_color.*`, `cpdf_colorspace.h`, `cpdf_basedcs.h`,
  `cpdf_pattern.h`: access to colours, so that a rewritten page keeps
  DeviceCMYK, patterns and every array-based colour space. PDFium's writer only
  knows DeviceRGB and DeviceGray.
- `core/fpdfapi/page/cpdf_image.*`: replacing the stream of an image in place.
- `fpdfsdk/BUILD.gn`, `third_party/BUILD.gn`: the engine and its libraries as
  part of the build.
- `build/config/compiler/BUILD.gn`: short source paths in the binary.

### Changing the pinned revision

Edit `PDFIUM_PIN`, run `gclient sync --revision pdfium@<new>` in
`core/build/gsrc` and run `make build` again. The files in `core/patches` are
full copies, so PDFium's changes to those files have to be merged by hand.

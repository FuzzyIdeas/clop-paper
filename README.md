# Clop Paper

Clop Paper makes PDF files smaller. It is the PDF engine of [Clop](https://lowtechguys.com/clop), and it is a modified version of [Hyper Compress](https://github.com/alam00000/bentopdf-hyper-compress) by BentoPDF, which is built on Google's PDFium.

It re-encodes images, subsets fonts, rewrites content streams and removes objects that nothing uses. The repository has four parts:

- `core/` is the engine, written in C++ and compiled into PDFium, and the worker that runs it.
- `cli/` is the command line tool. [docs/cli.md](docs/cli.md) describes its options.
- `sdk/node/` is the Node SDK, described in [docs/node-sdk.md](docs/node-sdk.md).
- `sdk/native/` is the C library, described in [docs/c-api.md](docs/c-api.md).

The rules that every result follows are in [docs/guarantees.md](docs/guarantees.md).

## The worker

The `clop-paper` worker does the compression in a process of its own. It takes the input, the output and any number of `id=value` options, with the ids from `core/include/fpdf_compress.h`:

```bash
clop-paper in.pdf out.pdf 1=150 2=50 progress
```

With the `progress` argument, it prints one `PROGRESS <stage> <done> <total>` line to stderr for each step. The CLI and the SDK run the worker, pack its output with qpdf and keep the original when the result isn't smaller.

## What changed from Hyper Compress

Clop Paper started from Hyper Compress 1.1.3. These are the changes made here:

- **Layers for every image of text.** Hyper Compress splits scanned pages into a sharp 1-bit mask and a low-resolution background. Clop Paper does this for each image on a page and compares every part with the original. The parts that don't match are kept as JPEG.
- **Smaller lossless streams.** Flate streams are packed with libdeflate, and lossless images get PNG predictors.
- **Fonts in patterns, Type 3 glyphs and annotations** are subset too.
- **Colours stay the same** for images in CalRGB, CalGray and Lab colour spaces.
- **Encrypted files stay readable** when they store the encryption dictionary directly in the trailer.
- **Progress and cancellation** in the engine, the C library and the worker.
- **Intel Macs** are supported next to Apple Silicon.
- **The CMYK profile is read from macOS**, for the conversions between RGB and CMYK. Hyper Compress has a profile built in.

Other fixes come from later versions of Hyper Compress, such as the lossless repacking of JPEG images. [NOTICE.md](NOTICE.md) lists them with their commits.

Hyper Compress 1.1.4 also solved three problems that Clop Paper solves in its own code. Black and white images are encoded without symbol matching by default, subset fonts keep glyph 0, and layers with different names stay separate when duplicate objects are merged.

The web app, the server, the WebAssembly build, the Docker image and the npm packages of Hyper Compress are not included, and the build scripts only support macOS.

## Building

The engine compiles inside a PDFium checkout of about 10 GB. [BUILDING.md](BUILDING.md) explains how to get it.

```bash
make build        # the worker and the C library for Apple Silicon, and qpdf
make universal    # the same for Intel Macs, and a universal worker
make check        # type checks, lint and tests
make regress      # compress the test PDFs with every preset and compare the pages
```

[NOTICE.md](NOTICE.md) lists the original work and the third-party components.

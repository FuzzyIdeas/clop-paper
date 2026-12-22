# Notices

## Original work

Clop Paper is a modified version of Hyper Compress, Copyright BentoPDF
(https://github.com/alam00000/bentopdf-hyper-compress), licensed under the GNU Affero General
Public License v3.0.

## Modifications

Modified by Alin Panaitiu (The Low-Tech Guys) since 9 November 2026. The modified version is
licensed under the GNU Affero General Public License v3.0 as well. Its source is at
https://github.com/FuzzyIdeas/clop-paper, and the README there lists the changes.

## Fixes from later versions of Hyper Compress

These fixes were ported from commits of Hyper Compress that came after version 1.1.3:

| Fix | Commit |
|---|---|
| Lossless repacking of JPEG images with optimised Huffman tables, palettes only where they are smaller than the JPEG | [3b2aef5](https://github.com/alam00000/bentopdf-hyper-compress/commit/3b2aef5) |
| PieceInfo removed from every object, lossy CMYK images re-encoded at their size | [7c49828](https://github.com/alam00000/bentopdf-hyper-compress/commit/7c49828) |
| Colours of CMYK JPEG images that have no Adobe marker | [e412983](https://github.com/alam00000/bentopdf-hyper-compress/commit/e412983) |
| References to missing objects dropped, masks of spot colour images kept | [992908a](https://github.com/alam00000/bentopdf-hyper-compress/commit/992908a) |
| Pages with a content stream that fails to decode | [c2e127d](https://github.com/alam00000/bentopdf-hyper-compress/commit/c2e127d) |
| Endless walk over nested forms when flattening ICC profiles | [9a920f4](https://github.com/alam00000/bentopdf-hyper-compress/commit/9a920f4) |
| Images with a preblended soft mask | [f436b61](https://github.com/alam00000/bentopdf-hyper-compress/commit/f436b61) |
| CIDSet and CharSet dropped from subset fonts | [a905c85](https://github.com/alam00000/bentopdf-hyper-compress/commit/a905c85) |
| Endless walk over form fields when looking for signatures | [d9536e8](https://github.com/alam00000/bentopdf-hyper-compress/commit/d9536e8) |
| Test for encrypted files that open without a password | [b687f1a](https://github.com/alam00000/bentopdf-hyper-compress/commit/b687f1a) |

## Third-party components

This software is based in part on the work of the Independent JPEG Group.

Portions of this software are copyright © The FreeType Project (https://freetype.org). All rights
reserved.

Each component is under its own license. The locations are in the source repository, where the
license texts are in the folders under `core/third_party`. The build scripts download the other
components.

| Component | License | Location |
|---|---|---|
| PDFium and its bundled dependencies (zlib, libjpeg-turbo, libopenjpeg, lcms2, freetype, libpng, libtiff, agg, abseil, harfbuzz, ICU) | BSD-3-Clause and component licenses | changed files in `core/patches`, license in `core/third_party/pdfium`; the rest in the pinned checkout |
| Brotli | MIT | in the PDFium checkout, `third_party/brotli` |
| qpdf | Apache-2.0 | downloaded by `cli/build-qpdf.sh` |
| jpegli | BSD-3-Clause | downloaded by `core/build/build-jpegli-mac.sh` |
| Highway | Apache-2.0 | downloaded with jpegli |
| Leptonica | Leptonica License (BSD-style) | `core/third_party/leptonica` |
| jbig2enc | Apache-2.0 | `core/third_party/jbig2enc` |
| libdeflate | MIT | `core/third_party/libdeflate` |
| AFDKO (subset) | Apache-2.0 | `core/third_party/afdko` |
| DM Sans | SIL Open Font License 1.1 | embedded in `tests/regression/failset/synthetic-*.pdf` |

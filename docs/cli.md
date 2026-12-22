# CLI

The `clop-paper` command compresses one PDF at a time. It needs Node.js 22 or newer and the engine, which `make build` puts in `cli/prebuilt`.

## Installing

Run this in the repository, after `make build`:

```bash
npm ci
npm run build
npm install -g .
```

The global command is a link to the repository, so the folder has to stay where it is.

## First run

```bash
clop-paper input.pdf output.pdf
```

It prints the path of the result and the size before and after:

```
output.pdf
  2593056 -> 1250960 bytes (52% smaller)
```

The second line can end with one of these notes:

- `[signed: original preserved]`: the input has a digital signature, so it was returned unchanged.
- `[target met]` or `[target NOT met - best effort]`: the result of `--target-size`.

When a requested step is skipped, a `warning:` line on stderr says which one and why.

## Usage

```
clop-paper <input.pdf> [output.pdf] [--preset low|medium|high|lossless]
                               [--password PW] [--set key=value ...]
                               [--brotli] [--mrc off|auto|force]
                               [--target-size N[KB|MB]] [--report FILE]
```

Without an output path, the result is written next to the input as `<input>-compressed.pdf`:

```bash
clop-paper report.pdf        # writes report-compressed.pdf
```

Two flags print information and exit:

```bash
clop-paper --help      # the full option list with examples (also -h)
clop-paper --version   # the installed version (also -v)
```

## Flags

### `--preset`

```bash
clop-paper in.pdf out.pdf --preset high
```

| Preset | Image quality | Image resolution | Use |
|---|---|---|---|
| `low` | 80 | 200 dpi | little compression, for printing |
| `medium` | 50 | 150 dpi | the default |
| `high` | 20 | 72 dpi | the smallest files, for reading on a screen |
| `lossless` | unchanged | unchanged | no change to any pixel |

### `--password`

```bash
clop-paper locked.pdf out.pdf --password hunter2
```

The password of an encrypted input. A wrong password fails with `error: decrypt_failed`, and nothing is written.

### `--target-size`

```bash
clop-paper scan.pdf out.pdf --target-size 2MB
```

Takes `KB`, `MB` or a number of bytes. The highest image quality that fits under the target is used. When nothing fits, quality goes down to 5, and then the resolution goes down to 72, 50 and 36 dpi.

When the target can't be reached, the result is the smallest file that was found, with the note `[target NOT met - best effort]` and a warning that gives its size. The command still exits with 0. For documents that only have images, `--set rasterizePages=true` can make the file smaller still.

### `--set`

```bash
clop-paper in.pdf out.pdf --set grayscale=true --set imageQuality=40
```

Changes one option of the preset, and can be repeated. Every name, range and default is in `sdk/node/options.ts`. Two examples:

```bash
clop-paper scan.pdf out.pdf --set rasterizePages=true --set rasterizeDpi=100
clop-paper report.pdf out.pdf --set preserveConformance=true
```

The first replaces the pages of a scan with rendered images. The second keeps a PDF/A document valid and skips every step that would break the standard.

More examples:

```bash
clop-paper in.pdf out.pdf --set colorTarget=cmyk        # convert images, text and vectors to CMYK
clop-paper in.pdf out.pdf --set maxDpiColor=150 --set maxDpiGray=150 --set maxDpiMono=300
clop-paper in.pdf out.pdf --set annotations=remove --set removeActions=true --set removeMetadata=true
clop-paper in.pdf out.pdf --set linearize=true --set minVersion=1.7
clop-paper in.pdf out.pdf --set speed=fast
```

`annotations` takes `keep`, `flatten` or `remove`. The older `removeAnnots=true` means `annotations=flatten`.

### `--brotli`

```bash
clop-paper in.pdf out.pdf --brotli
```

The same as `--set brotli=true`: streams are compressed with Brotli, from PDF 2.0. Files get smaller, but only some readers can open them (MuPDF 1.26, Ghostscript 10.06, Firefox), so it is off by default.

### `--mrc`

```bash
clop-paper scan.pdf out.pdf --mrc auto
```

The same as `--set mrc=auto`: images of text, such as scanned pages and screenshots, are stored as layers. The text becomes a sharp 1-bit mask with a low-resolution layer for the colour of the ink. The paper behind it is stored at about 100 dpi. The result is usually several times smaller than one picture of the whole page, and the text stays sharp at any `imageMaxDpi`.

Each image is rebuilt from its layers and compared with the original in small tiles. A tile that doesn't match (a photo, a stamp, a faint pencil mark) is kept as a JPEG patch of the original. An image stays as it is when more than a fifth of it would need patches, when it has almost no ink, or when the layers aren't clearly smaller.

With `force`, the layers are used whenever they are smaller than the original image. The options `mrcBackgroundDpi`, `mrcBackgroundQuality`, `mrcForegroundQuality` and `mrcDetectPhotos` have no effect. Layers are off by default and are never used with `--preset lossless`.

### `--report`

```bash
clop-paper in.pdf out.pdf --report report.json
```

Writes a JSON report with three parts:

- every font, with its type and what happened to it (kept, subset, unembedded, merged, recompressed or removed)
- every page image, with its page, resolution, colour space, codec and size before and after
- how many items each cleanup removed, such as metadata, bookmarks, attachments, annotations and thumbnails

Images inside form XObjects are not listed. The Node SDK returns the same report when `compress` gets `report: true`.

## Exit codes

| Code | Meaning |
|---|---|
| 0 | success, also when nothing could be saved or the target was not met |
| 1 | any error; the message is on stderr |
| 2 | bad usage; the usage text is on stderr |

## Troubleshooting

**`error: decrypt_failed`.** The input is encrypted, and the password is wrong or missing. Pass it with `--password`.

**`error: no clop-paper binary for <platform>`.** The engine isn't built. Run `make build`, or set `CLOP_PAPER_DRV` to the path of a worker.

**The output is 0% smaller.** The preset can't make the document smaller, so the output is a copy of the input. Try `--preset high`, or `--set rasterizePages=true` for scans.

**A warning mentions rasterize.** The document has text, so its pages were not turned into images. [guarantees.md](guarantees.md) explains why.

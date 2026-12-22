# Node SDK

The SDK is what the CLI is built on. It needs Node.js 22 or newer and works only as an ES module.

Build the engine with `make build`, then install the package from the repository folder:

```bash
npm ci && npm run build            # in the repository
npm install /path/to/clop-paper    # in your project
```

The engine is read from `cli/prebuilt`. The environment variables `CLOP_PAPER_DRV` and `CLOP_PAPER_QPDF` set other paths for the worker and for qpdf.

## Example

Save this as `compress.mjs` next to an `input.pdf`:

```js
import { compress } from 'clop-paper';

const result = await compress({
  sourcePath: 'input.pdf',
  savePath: 'output.pdf',
  preset: 'medium',
});

const pct = Math.round((1 - result.compressedSize / result.originalSize) * 100);
console.log(`${result.originalSize} -> ${result.compressedSize} bytes (${pct}% smaller)`);
for (const w of result.warnings) console.warn('skipped:', w);
```

Run it with `node compress.mjs`. A plain `.js` file works too when `package.json` has `"type": "module"`.

## compress(input)

Compresses one PDF and returns a `Promise<CompressResult>`. A partial file is never written.

```ts
interface CompressInput {
  sourcePath: string;                              // path to the input PDF (required)
  savePath?: string;                               // default '<input>-compressed.pdf' beside the source
  preset?: 'low' | 'medium' | 'high' | 'lossless'; // default 'medium'
  options?: Partial<ClopPaperOptions>;         // overrides applied on top of the preset
  password?: string | null;                        // password for encrypted input
  targetSizeBytes?: number;                        // aim for a size; see metTarget
  report?: boolean | string;                       // return a report, and write it to a path
  signal?: AbortSignal;                            // cancel the run
  timeoutMs?: number;                              // timeout of each stage, default 600000 (10 minutes)
  totalTimeoutMs?: number;                         // timeout of the whole run
}

interface CompressResult {
  outputPath: string;
  originalSize: number;
  compressedSize: number;        // never larger than originalSize
  signed: boolean;               // input was digitally signed and returned untouched
  signaturesRemoved: boolean;  // removeSignatures stripped signatures so the document could be compressed
  pdfa: PdfaLevel | null;        // the input's PDF/A claim, e.g. { part: 2, conformance: 'b' }
  pdfaPreserved: boolean;        // output still carries a valid PDF/A claim
  metTarget: boolean | null;     // whether targetSizeBytes was met; null when no target was set
  warnings: string[];            // options requested but skipped, and why
  report?: PaperReport;          // fonts, images and cleanups, when a report was requested
}
```

- When `compressedSize` equals `originalSize`, nothing could be saved and the output is a copy of the input.
- With `signed: true`, the input has a digital signature and was returned unchanged.
- An empty `warnings` list means that every requested option was applied. [guarantees.md](guarantees.md) has the details.

## Recipes

### Encrypted PDFs

A password that a person types can be checked first:

```js
import { compress, verifyPassword } from 'clop-paper';

if (await verifyPassword('locked.pdf', password)) {
  await compress({ sourcePath: 'locked.pdf', savePath: 'out.pdf', password });
} else {
  // ask again
}
```

`verifyPassword(sourcePath, password, timeoutMs?)` returns a `Promise<boolean>` and compresses nothing. The timeout defaults to 60000.

### A size limit

```js
const r = await compress({
  sourcePath: 'scan.pdf',
  savePath: 'out.pdf',
  targetSizeBytes: 1024 * 1024,
});
if (r.metTarget === false) {
  console.log(`the smallest result is ${r.compressedSize} bytes`);
}
```

The highest image quality that fits under the target is used. When nothing fits, quality goes down to 5, and then the resolution goes down to 72, 50 and 36 dpi. When the target can't be reached, `metTarget` is `false` and the output is the smallest file that was found.

### Cancelling a long run

```js
const controller = new AbortController();
setTimeout(() => controller.abort(), 5000);

try {
  await compress({ sourcePath: 'huge.pdf', signal: controller.signal });
} catch (e) {
  if (e.code === 'cancelled') console.log('gave up after 5s');
}
```

### A folder of PDFs

```js
import { readdir } from 'node:fs/promises';
import { compress } from 'clop-paper';

for (const name of await readdir('.')) {
  if (!name.endsWith('.pdf')) continue;
  const r = await compress({ sourcePath: name, preset: 'medium' });
  console.log(name, '->', r.outputPath, r.compressedSize);
}
```

One file at a time is usually best, since each run already uses several threads.

### Custom settings

```js
await compress({
  sourcePath: 'scan.pdf',
  savePath: 'out.pdf',
  options: { rasterizePages: true, rasterizeDpi: 100, grayscale: true },
});
```

Options that aren't set come from the preset. Every option is described in `sdk/node/options.ts`.

## Errors

Every error is a `PaperError` with one of these codes:

| Code | Meaning |
|---|---|
| `decrypt_failed` | wrong or missing password for an encrypted input |
| `engine_error` | the engine could not process the document, or the engine isn't built |
| `timeout` | a stage exceeded `timeoutMs` |
| `cancelled` | the `AbortSignal` fired |

```js
import { compress, PaperError } from 'clop-paper';

try {
  await compress({ sourcePath: 'in.pdf' });
} catch (e) {
  if (e instanceof PaperError) {
    console.error(e.code, e.message);
  } else {
    throw e;
  }
}
```

The engine runs in a separate process with a timeout, so a file that crashes or hangs it only stops that process.

## Helpers

```js
import {
  CLOP_PAPER_PRESETS,         // the four presets as full option objects
  normalizePaperOptions, // clamp and complete a partial options object
  resolveOptions,        // the options that a CompressInput runs with
  buildPaperTokens,      // the id=value options that the worker gets
  CLOP_PAPER_OPTION_DOCS,     // group, type, range, default and description of every option
} from 'clop-paper';
```

## Types

```ts
import type {
  CompressInput, CompressResult, ClopPaperOptions,
  CompressLevel, PaperErrorCode, PdfaLevel,
} from 'clop-paper';
```

## Troubleshooting

**`SyntaxError: Cannot use import statement outside a module`.** Node reads the file as CommonJS. Name it `.mjs`, or add `"type": "module"` to `package.json`.

**`PaperError: no clop-paper binary for <platform>`.** The engine isn't built. Run `make build`, or set `CLOP_PAPER_DRV`.

**`decrypt_failed` with a password that should work.** The PDF may have two passwords, one for opening it and one for its owner. Try the other one.


# Guarantees

These rules hold for the CLI and the Node SDK. The last section says which of them the C library follows too.

## The output is never larger than the input

The result is compared with the original, and the smaller file is returned. When nothing can be saved, the output is a copy of the input.

## Signed documents come back untouched

Changing a signed PDF breaks its signature, so a document with a digital signature is returned byte for byte. The result reports `signed: true`.

The `removeSignatures` option strips the signatures instead. The visible signature stays on the page, the document is compressed, and the result reports `signaturesRemoved: true` with a warning. The output is no longer signed and can be signed again.

## PDF/A documents stay valid, or stop claiming to be PDF/A

With `preserveConformance`, every step that would break the standard is skipped. Without it, the PDF/A claim is removed when the document no longer meets the standard. Each skipped step is listed in `warnings`.

## Pages with text are not turned into pictures

`rasterizePages` replaces pages with rendered images. That helps with scans, but it destroys real text. The engine looks for text on every page, including text inside forms and invisible OCR layers, and doesn't rasterize a document that has any. The result's `warnings` say so.

`rasterizeText` turns this check off. Text can then no longer be selected or searched, and links stop working.

## A target size gets the best quality that fits

With a target size, the highest image quality that fits under it is used. When nothing fits, quality goes down to 5, and then the resolution goes down to 72, 50 and 36 dpi.

If the target can't be reached, the result is the smallest file that was found, with `metTarget: false` and a warning that gives its size. Pages are only rasterized for a target when `rasterizePages` is set.

## Skipped steps are reported

When a requested step is skipped, the result's `warnings` say which one and why. An empty list means that every requested option was applied. Errors have a type: `decrypt_failed`, `engine_error`, `timeout` or `cancelled`.

## Damaged files can't crash the caller

The CLI and the SDK run the engine in a separate process, so a file that crashes or hangs it doesn't take the calling program down. `make fuzz` runs the engine on random input, starting from the files in `fuzz/corpus`.

## The C library

The C library keeps the signatures of signed documents valid and refuses to rasterize text in the same way. It runs inside the calling process and doesn't compare sizes, so a program that uses it has to check that the output is smaller.

export { compress, resolveOptions, verifyPassword } from './engine.js';
export type { CompressInput, CompressResult, PaperErrorCode } from './engine.js';
export { PaperError } from './engine.js';
export type { PdfaLevel } from './pdfa.js';
export {
  buildPaperTokens,
  normalizePaperOptions,
  CLOP_PAPER_OPTION_DOCS,
  type ClopPaperOptions,
  type PaperOptionDoc,
  type PaperOptionGroup,
} from './options.js';
export { CLOP_PAPER_PRESETS, type CompressLevel } from './presets.js';

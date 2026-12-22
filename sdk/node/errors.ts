export type PaperErrorCode =
  | 'decrypt_failed'
  | 'engine_error'
  | 'timeout'
  | 'cancelled';

export class PaperError extends Error {
  readonly code: PaperErrorCode;
  constructor(code: PaperErrorCode, message?: string) {
    super(message ?? code);
    this.name = 'PaperError';
    this.code = code;
  }
}

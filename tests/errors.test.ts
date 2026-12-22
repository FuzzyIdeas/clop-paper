import { test } from 'node:test';
import { spawnSync } from 'node:child_process';
import assert from 'node:assert/strict';
import { mkdtempSync, readFileSync, writeFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { compress, PaperError } from '../sdk/node/index.js';
import { hasEngine, prebuiltBin, richTextPdf, signedPdf, textPdf } from './helpers.js';

const engine = hasEngine();
const opts = { skip: engine ? false : 'built worker/qpdf not present' };

test('a missing sourcePath rejects with a typed error', async () => {
  await assert.rejects(
    () => compress({ sourcePath: '' }),
    (err: unknown) => err instanceof PaperError && err.code === 'engine_error',
  );
});

test('a wrong password on an encrypted file rejects as decrypt_failed', opts, async () => {
  const dir = mkdtempSync(path.join(tmpdir(), 'paper-enc-'));
  try {
    const plain = path.join(dir, 'plain.pdf');
    const enc = path.join(dir, 'enc.pdf');
    const out = path.join(dir, 'out.pdf');
    writeFileSync(plain, textPdf());
    const qpdf = process.env.CLOP_PAPER_QPDF ??
      path.resolve(path.dirname(new URL(import.meta.url).pathname), '..', '..', 'cli', 'prebuilt', 'qpdf');
    const r = spawnSync(qpdf, ['--encrypt', 'user', 'owner', '256', '--', plain, enc]);
    if (r.status !== 0) {
      return;
    }
    await assert.rejects(
      () => compress({ sourcePath: enc, savePath: out, password: 'wrong' }),
      (err: unknown) => err instanceof PaperError && err.code === 'decrypt_failed',
    );
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
});

test('a correct password decrypts and compresses through the stdin path', opts, async () => {
  const dir = mkdtempSync(path.join(tmpdir(), 'paper-enc-ok-'));
  try {
    const plain = path.join(dir, 'plain.pdf');
    const enc = path.join(dir, 'enc.pdf');
    const out = path.join(dir, 'out.pdf');
    writeFileSync(plain, textPdf());
    const qpdf = process.env.CLOP_PAPER_QPDF ??
      path.resolve(path.dirname(new URL(import.meta.url).pathname), '..', '..', 'cli', 'prebuilt', 'qpdf');
    const r = spawnSync(qpdf, ['--encrypt', 'user', 'owner', '256', '--', plain, enc]);
    if (r.status !== 0) {
      return;
    }
    const result = await compress({ sourcePath: enc, savePath: out, password: 'user' });
    assert.ok(result.compressedSize > 0);
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
});

const OWNER_ONLY = [['128', '--use-aes=n'], ['128', '--use-aes=y'], ['256']];

function qpdf(...args: string[]) {
  return spawnSync(prebuiltBin('qpdf'), args, { encoding: 'utf8' });
}

// Encrypts `plain` so that it opens without a password. With `inline`, the encryption dictionary is
// written in the trailer itself, and the object that held it is left unused.
function encryptOwnerOnly(plain: string, enc: string, args: string[], inline: boolean, streams: string): void {
  const r = qpdf(
    '--allow-weak-crypto', '--stream-data=uncompress', `--object-streams=${streams}`,
    '--encrypt', '', 'owner', ...args, '--', plain, enc,
  );
  assert.equal(r.status, 0, r.stderr);
  if (!inline) {
    return;
  }
  const pdf = readFileSync(enc, 'latin1');
  const num = /\/Encrypt (\d+) 0 R/.exec(pdf)?.[1];
  const dict = new RegExp(`\\n${num} 0 obj\\s*(<<[^]*?>>)\\s*endobj`).exec(pdf)?.[1];
  assert.ok(dict, 'no encryption dictionary');
  writeFileSync(enc, pdf.replace(`/Encrypt ${num} 0 R`, () => `/Encrypt ${dict}`), 'latin1');
  assert.equal(qpdf('--check', enc).status, 0, 'bad test file');
}

function assertReadable(out: string, label: string): void {
  assert.equal(qpdf('--is-encrypted', out).status, 0, `${label}: encryption lost`);
  const check = qpdf('--check', '--warning-exit-0', out);
  assert.equal(check.status, 0, `${label}: ${check.stdout}${check.stderr}`);
}

for (const inline of [false, true]) {
  test(`a file that opens without a password stays readable${inline ? ' with its encryption in the trailer' : ''}`, opts, async () => {
    const dir = mkdtempSync(path.join(tmpdir(), 'paper-enc-owner-'));
    try {
      const plain = path.join(dir, 'plain.pdf');
      const enc = path.join(dir, 'enc.pdf');
      const out = path.join(dir, 'out.pdf');
      writeFileSync(plain, richTextPdf());
      for (const args of OWNER_ONLY) {
        encryptOwnerOnly(plain, enc, args, inline, 'disable');
        const result = await compress({ sourcePath: enc, savePath: out, preset: 'lossless' });
        assert.ok(result.compressedSize < result.originalSize, `${args.join(' ')}: not compressed`);
        assertReadable(out, args.join(' '));
      }
    } finally {
      rmSync(dir, { recursive: true, force: true });
    }
  });
}

// The worker appends to a signed document, and its cross-reference stream comes after the encryption.
test('a signed file that opens without a password stays readable with its encryption in the trailer', opts, () => {
  const dir = mkdtempSync(path.join(tmpdir(), 'paper-enc-signed-'));
  try {
    const plain = path.join(dir, 'plain.pdf');
    const enc = path.join(dir, 'enc.pdf');
    const out = path.join(dir, 'out.pdf');
    writeFileSync(plain, signedPdf());
    for (const args of OWNER_ONLY) {
      encryptOwnerOnly(plain, enc, args, true, 'generate');
      const r = spawnSync(prebuiltBin('clop-paper'), [enc, out], { encoding: 'utf8' });
      assert.equal(r.status, 0, r.stderr);
      assertReadable(out, args.join(' '));
    }
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
});

test('an exhausted total-timeout budget surfaces as timeout, not decrypt_failed', opts, async () => {
  const dir = mkdtempSync(path.join(tmpdir(), 'paper-enc-to-'));
  try {
    const plain = path.join(dir, 'plain.pdf');
    const enc = path.join(dir, 'enc.pdf');
    const out = path.join(dir, 'out.pdf');
    writeFileSync(plain, textPdf());
    const qpdf = process.env.CLOP_PAPER_QPDF ??
      path.resolve(path.dirname(new URL(import.meta.url).pathname), '..', '..', 'cli', 'prebuilt', 'qpdf');
    const r = spawnSync(qpdf, ['--encrypt', 'user', 'owner', '256', '--', plain, enc]);
    if (r.status !== 0) {
      return;
    }
    await assert.rejects(
      () => compress({ sourcePath: enc, savePath: out, password: 'user', totalTimeoutMs: 1 }),
      (err: unknown) => err instanceof PaperError && err.code === 'timeout',
    );
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
});

test('corrupt input degrades to the original bytes, not a throw', opts, async () => {
  const dir = mkdtempSync(path.join(tmpdir(), 'paper-bad-'));
  try {
    const src = path.join(dir, 'bad.pdf');
    const out = path.join(dir, 'out.pdf');
    const garbage = Buffer.from('%PDF-1.7\nnot a real pdf body\n%%EOF');
    writeFileSync(src, garbage);
    const result = await compress({ sourcePath: src, savePath: out });
    assert.ok(result.compressedSize > 0);
    assert.ok(result.compressedSize <= result.originalSize);
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
});

import { createHash } from 'node:crypto';

export function sourceDigest(contents: string | Uint8Array): string {
  return createHash('sha256').update(contents).digest('hex');
}

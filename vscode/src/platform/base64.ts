
import { Buffer } from "node:buffer";

function decodeBase64Bytes(data: string) {
  return [...Buffer.from(data, "base64")];
}

export { decodeBase64Bytes };

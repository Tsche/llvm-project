
import * as path from "node:path";

function normalizedSourcePath(filePath: string) {
  const normalized = path.normalize(filePath);
  return process.platform === "win32" ? normalized.toLowerCase() : normalized;
}

function resolvedSourcePath(filePath: string) {
  return normalizedSourcePath(path.resolve(filePath));
}

function normalizedTracePath(filePath: string, baseDirectory: string) {
  return normalizedSourcePath(
    path.isAbsolute(filePath) ? filePath : path.resolve(baseDirectory, filePath),
  );
}

export { normalizedSourcePath, resolvedSourcePath, normalizedTracePath };

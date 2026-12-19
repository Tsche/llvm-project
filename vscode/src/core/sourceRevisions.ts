// Imported cost traces do not contain source hashes. Pin the revision first
// displayed after loading, then suppress positions if that buffer changes.
// This detects later edits; it cannot verify the source at trace generation.
export class SourceRevisions {
  private readonly revisions = new Map<string, string | false>();
  clear(): void { this.revisions.clear(); }
  changed(file: string): void {
    // An edit before first display has no known original revision to restore.
    if (!this.revisions.has(file)) this.revisions.set(file, false);
  }
  allows(file: string, revision: string, dirty: boolean): boolean {
    if (dirty) { this.changed(file); return false; }
    const previous = this.revisions.get(file);
    if (previous === undefined) { this.revisions.set(file, revision); return true; }
    return previous === revision;
  }
}

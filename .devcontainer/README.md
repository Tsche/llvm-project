# LLVM constexpr development container

Open the repository in VS Code and run **Dev Containers: Reopen in Container**.
The host needs Docker and VS Code's Dev Containers extension. Container creation
prepares extension tooling only: it does not configure LLVM or build Clang.
The default `dev.sh` action is also extension setup.

```sh
bash .devcontainer/dev.sh extension-setup
npm test --prefix vscode
npm run check --prefix vscode
```

**During the current continuation, never rebuild Clang or regenerate its build.**
The existing explicit `configure`, `build` and `test` actions are native workflows
for separate future work; `test` builds native prerequisites too. Do not use them
for this continuation. See [the root TODO](../TODO.md).

The image includes Clang, LLD, clangd, GDB, Ninja, CMake 3.31.6, Python, and
Ubuntu's Node.js/npm. It also includes TypeScript 5.8.3 (both `tsc` and the
`tsserver` language service), `@types/node` 18.19.86 and `@types/vscode` 1.75.0.
Versions and transitive dependencies are pinned in
[typescript/package-lock.json](typescript/package-lock.json). Downloads happen
when the image is created, not when the extension agent begins its task.

Post-create copies the image's packages into ignored `vscode/node_modules`, so
ordinary project resolution, `node_modules/.bin/tsc` and VS Code IntelliSense
work without a later install. Setup is repeatable and refuses to overwrite a
different installed package version. The image also exposes `tsc`/`tsserver` on
PATH and selects its TypeScript SDK for VS Code. Rerun `extension-setup` if the
workspace's local packages are removed. Neither setup nor typechecking needs a
Clang build. The container image must be created/updated to get this tooling;
editing these files does not install it into the current host environment.

The extension uses strict TypeScript with separate host and browser outputs.
Its [migration milestone](../constexpr-todos/status/extension.md) passed type,
test, emitted-resource and npm packaging checks. The runtime/API minimum was
audited against VS Code 1.75; development tests use Node 18. These checks do not
establish execution in that exact extension host or validate VSCE packaging.
Use `npm run build --prefix vscode` for an extension-only build or `npm run watch`
from `vscode/` for host/browser watchers; neither invokes native build tools.

Existing native build outputs are on the remote VS Code PATH, and the adapter
setting points to `build-devcontainer/bin/clang-constexpr-debug`. A matching
adapter must already exist to debug native changes in this continuation; an
older executable doesn't validate the current source.
For extension development, open `vscode/` in the container
and launch an Extension Development Host with `--extensionDevelopmentPath`
pointing to that directory. See [the extension documentation](../vscode/README.md).


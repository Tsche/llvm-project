import { object, integer, stopInfo, sourceRange, capabilities } from '../../protocol/inspection.js';
import type { SourceRange, StopInfo, InspectionCapabilities, LaunchConfiguration } from '../../protocol/types.js';
import type { Logger } from './types.js';

import * as crypto from "node:crypto";
import * as fs from "node:fs";
import * as os from "node:os";
import * as path from "node:path";
import * as vscode from "vscode";

const DEBUG_TYPE = "clang-constexpr";
const CONFIG_SECTION = "clang-constexpr";
const DEFAULT_ADAPTER =
  process.platform === "win32"
    ? "clang-constexpr-debug.exe"
    : "clang-constexpr-debug";

class ExtensionLogger {
  constructor(private readonly channel: vscode.OutputChannel) {
  }

  write(level: string, message: string) {
    this.channel.appendLine(
      `${new Date().toISOString()} [${level}] ${message}`,
    );
  }

  info(message: string) {
    this.write("info", message);
  }

  error(message: string) {
    this.write("error", message);
  }

  show() {
    this.channel.show(true);
  }

  dap(direction: string, message: unknown, folder: vscode.WorkspaceFolder | undefined) {
    const trace = configurationFor(folder).get("trace", "off");
    if (trace === "off") {
      return;
    }
    if (trace === "verbose") {
      let body;
      try {
        body = JSON.stringify(message);
      } catch {
        body = "<message could not be serialized>";
      }
      this.write("dap", `${direction} ${body}`);
      return;
    }
    this.write("dap", `${direction} ${describeDAPMessage(message)}`);
  }

  adapterOutput(message: unknown) {
    if (!object(message) || message.type !== "event" || message.event !== "output") {
      return;
    }
    const body = object(message.body) ? message.body : {};
    const output = body.output;
    if (typeof output !== "string" || output.length === 0) {
      return;
    }
    const level = body.category === "stderr" ? "error" : "adapter";
    for (const line of output.trimEnd().split("\n")) {
      this.write(level, line);
    }
  }
}

function describeDAPMessage(message: unknown) {
  if (!object(message)) {
    return String(message);
  }
  if (message.type === "request") {
    return `request #${message.seq ?? "?"}: ${message.command ?? "<unknown>"}`;
  }
  if (message.type === "response") {
    const outcome = message.success ? "success" : `failure: ${message.message ?? "unknown error"}`;
    return `response #${message.seq ?? "?"} to #${message.request_seq ?? "?"}: ${message.command ?? "<unknown>"} (${outcome})`;
  }
  if (message.type === "event") {
    return `event #${message.seq ?? "?"}: ${message.event ?? "<unknown>"}`;
  }
  return `message: ${message.type ?? "<unknown>"}`;
}

function errorText(error: unknown) {
  return error instanceof Error ? error.stack ?? error.message : String(error);
}

function configurationFor(folder: vscode.WorkspaceFolder | undefined) {
  return vscode.workspace.getConfiguration(CONFIG_SECTION, folder?.uri);
}

function activeSourceDocument() {
  const editor = vscode.window.activeTextEditor;
  if (!editor || editor.document.uri.scheme !== "file") {
    return undefined;
  }
  if (editor.document.languageId !== "c" && editor.document.languageId !== "cpp") {
    return undefined;
  }
  return editor.document;
}

function defaultConfiguration(folder: vscode.WorkspaceFolder | undefined, document: vscode.TextDocument | undefined) {
  const settings = configurationFor(folder);
  const sourcePath = document?.uri.fsPath ?? "${file}";
  const workingDirectory = folder?.uri.fsPath ??
    (document ? path.dirname(document.uri.fsPath) : "${workspaceFolder}");
  const configuredArguments: unknown = settings.get<unknown>('defaultArguments', []);
  const args = Array.isArray(configuredArguments) && configuredArguments.length === 0
    ? document?.languageId === 'cpp' ? ['-std=c++20'] : [] : configuredArguments;

  return {
    type: DEBUG_TYPE,
    request: "launch",
    name: "Debug constexpr in current file",
    program: sourcePath,
    cwd: workingDirectory,
    args,
    stopOnEntry: settings.get("defaultStopOnEntry", false),
    skipStandardLibrary: settings.get("defaultSkipStandardLibrary", false),
    skipTemplateInstantiations:
      settings.get("defaultSkipTemplateInstantiations", false),
    stepGranularity: settings.get("defaultStepGranularity", "expression"),
    opcodeEvents: true,
    inspection: { version: 1, runId: crypto.randomUUID() },
  };
}

function launchProblem(config: Record<string, unknown>, complete: boolean): string | undefined {
  for (const field of ['type', 'request', 'name'] as const)
    if (config[field] !== undefined && typeof config[field] !== 'string') return `'${field}' must be a string`;
  if (config.program !== undefined && typeof config.program !== 'string') return "'program' must be a source-file path";
  if (complete && (typeof config.program !== 'string' || !config.program)) return "'program' must be a source-file path";
  if (config.cwd !== undefined && typeof config.cwd !== 'string') return "'cwd' must be a path";
  if ((complete || config.args !== undefined) && (!Array.isArray(config.args) ||
      !config.args.every((argument: unknown) => typeof argument === 'string'))) return "'args' must be an array of strings";
  for (const field of ['stopOnEntry', 'skipStandardLibrary', 'skipTemplateInstantiations', 'opcodeEvents'] as const)
    if ((complete || config[field] !== undefined) && typeof config[field] !== 'boolean') return `'${field}' must be a boolean`;
  if ((complete || config.stepGranularity !== undefined) && config.stepGranularity !== 'expression' && config.stepGranularity !== 'opcode')
    return "'stepGranularity' must be 'expression' or 'opcode'";
  return undefined;
}

class ConstexprDebugConfigurationProvider implements vscode.DebugConfigurationProvider {
  constructor(private readonly logger: Logger) {}
  private invalid(message: string): undefined {
    this.logger.error(`Launch validation failed: ${message}.`);
    void vscode.window.showErrorMessage(`The clang-constexpr launch property ${message}.`);
    return undefined;
  }
  provideDebugConfigurations(folder: vscode.WorkspaceFolder | undefined) {
    return [defaultConfiguration(folder, activeSourceDocument())];
  }
  resolveDebugConfiguration(folder: vscode.WorkspaceFolder | undefined, raw: unknown): LaunchConfiguration | undefined {
    if (!object(raw)) return this.invalid('configuration must be an object');
    const config: Record<string, unknown> = !raw.type && !raw.request && !raw.name
      ? defaultConfiguration(folder, activeSourceDocument()) : { ...raw };
    const problem = launchProblem(config, false);
    if (problem) return this.invalid(problem);
    config.type ??= DEBUG_TYPE; config.request ??= 'launch'; config.name ??= 'Debug constexpr';
    if (config.request !== 'launch') return this.invalid("'request' must be 'launch'");
    if (config.program === undefined || config.program === '') {
      const document = activeSourceDocument();
      if (!document) return this.invalid("'program' must name a saved C/C++ source file, or one must be open in the editor");
      config.program = document.uri.fsPath;
    }
    // Custom fields stay unknown until checked, even though the editor's
    // DebugConfiguration interface has an API-level any index signature.
    if (typeof config.program !== 'string') return this.invalid("'program' must be a source-file path");
    const settings = configurationFor(folder);
    if (config.cwd === undefined) {
      const document = activeSourceDocument();
      config.cwd = folder?.uri.fsPath ?? (path.isAbsolute(config.program) ? path.dirname(config.program)
        : document && path.dirname(document.uri.fsPath));
    }
    if (config.args === undefined) {
      const configuredArguments: unknown = settings.get<unknown>('defaultArguments', []);
      config.args = Array.isArray(configuredArguments) && configuredArguments.length === 0
        ? activeSourceDocument()?.languageId === 'cpp' ? ['-std=c++20'] : [] : configuredArguments;
    }
    config.stopOnEntry ??= settings.get<unknown>('defaultStopOnEntry', false);
    config.skipStandardLibrary ??= settings.get<unknown>('defaultSkipStandardLibrary', false);
    config.skipTemplateInstantiations ??= settings.get<unknown>('defaultSkipTemplateInstantiations', false);
    config.stepGranularity ??= settings.get<unknown>('defaultStepGranularity', 'expression');
    config.opcodeEvents ??= true;
    config.inspection ??= { version: 1, runId: crypto.randomUUID() };
    const completedProblem = launchProblem(config, true);
    if (completedProblem) return this.invalid(completedProblem);
    if (typeof config.type !== 'string' || typeof config.name !== 'string' || typeof config.request !== 'string')
      return this.invalid('type, name and request must be strings');
    this.logger.info(`Resolved launch: program=${JSON.stringify(config.program)}, cwd=${JSON.stringify(config.cwd)}, arguments=${JSON.stringify(config.args)}`);
    return { ...config, type: config.type, name: config.name, request: config.request };
  }
  resolveDebugConfigurationWithSubstitutedVariables(_folder: vscode.WorkspaceFolder | undefined, raw: unknown): LaunchConfiguration | undefined {
    if (!object(raw)) return this.invalid('configuration must be an object');
    const problem = launchProblem(raw, true);
    if (problem) return this.invalid(problem);
    if (typeof raw.type !== 'string' || typeof raw.name !== 'string' || typeof raw.request !== 'string')
      return this.invalid('type, name and request must be strings');
    return { ...raw, type: raw.type, name: raw.name, request: raw.request };
  }
}

function expandAdapterPath(value: string, folder: vscode.WorkspaceFolder | undefined) {
  let result = value || DEFAULT_ADAPTER;
  if (result === "~" || result.startsWith(`~${path.sep}`)) {
    result = path.join(os.homedir(), result.slice(2));
  }
  if (folder) {
    result = result.replaceAll("${workspaceFolder}", folder.uri.fsPath);
  }
  result = result.replaceAll(/\$\{env:([^}]+)\}/g, (_match: string, name: string) => process.env[name] ?? "");
  if (looksLikePath(result) && !path.isAbsolute(result)) {
    result = path.resolve(folder?.uri.fsPath ?? process.cwd(), result);
  }
  return result;
}

function looksLikePath(command: string) {
  return path.isAbsolute(command) || command.includes("/") || command.includes("\\");
}

class ConstexprDebugAdapterDescriptorFactory {
  constructor(private readonly logger: Logger) {
  }

  async createDebugAdapterDescriptor(session: vscode.DebugSession) {
    const launch: unknown = session.configuration;
    const configuredPath = (object(launch) ? launch.debugAdapterPath : undefined) ??
      configurationFor(session.workspaceFolder).get("debugAdapterPath", DEFAULT_ADAPTER);
    if (typeof configuredPath !== "string" || configuredPath.trim().length === 0) {
      this.logger.error("The configured debug adapter path is empty or is not a string.");
      throw new Error(
        "clang-constexpr.debugAdapterPath must name the clang-constexpr-debug executable.",
      );
    }

    const command = expandAdapterPath(configuredPath, session.workspaceFolder);
    if (looksLikePath(command)) {
      try {
        await fs.promises.access(
          command,
          process.platform === "win32" ? fs.constants.F_OK : fs.constants.X_OK,
        );
      } catch {
        this.logger.error(`Debug adapter is not executable: ${command}`);
        this.logger.show();
        throw new Error(
          `The clang constexpr debug adapter is not executable: ${command}`,
        );
      }
    }

    const options: vscode.DebugAdapterExecutableOptions = {};
    if (session.workspaceFolder) {
      options.cwd = session.workspaceFolder.uri.fsPath;
    }
    const resolution = looksLikePath(command)
      ? "configured path"
      : "executable name resolved through PATH";
    this.logger.info(
      `Starting adapter: command=${JSON.stringify(command)}, args=["--dap"], cwd=${JSON.stringify(options.cwd)}, resolution=${resolution}`,
    );
    return new vscode.DebugAdapterExecutable(command, ["--dap"], options);
  }
}

class ConstexprDebugAdapterTrackerFactory {
  constructor(
    private readonly logger: Pick<ExtensionLogger, "info" | "error" | "show" | "dap" | "adapterOutput">,
    private readonly onEvaluationRoot: (session: vscode.DebugSession, root: SourceRange | undefined) => void,
    private readonly onStopped: (session: vscode.DebugSession, stop: StopInfo) => void,
    private readonly onContinued: (session: vscode.DebugSession) => void,
    private readonly onCapabilities: (session: vscode.DebugSession, caps: InspectionCapabilities) => void,
  ) {
  }

  createDebugAdapterTracker(session: vscode.DebugSession): vscode.DebugAdapterTracker {
    const label = `${session.name} (${session.id})`;
    let disconnectRequested = false;
    let terminated = false;
    let exitCode: unknown;
    let hitBreakpoint = false;
    let stopEpoch = 0;
    let pausedStop: StopInfo | undefined;
    const pendingResumes = new Map<number, { epoch: number; stop: StopInfo }>();
    const expireStop = (): void => { ++stopEpoch; pausedStop = undefined; pendingResumes.clear(); };
    return {
      onWillStartSession: () =>
        this.logger.info(`Debug session starting: ${label}`),
      onWillReceiveMessage: (raw: unknown) => {
        const message = object(raw) ? raw : {};
        if (message?.type === "request" && message.command === "disconnect") {
          disconnectRequested = true;
        }
        if (message?.type === "request" &&
            ["continue", "next", "stepIn", "stepOut", "stepBack", "reverseContinue", "restart"].includes(String(message.command))) {
          const epoch = ++stopEpoch;
          pendingResumes.clear();
          if (pausedStop && integer(message.seq)) pendingResumes.set(message.seq, { epoch, stop: pausedStop });
          this.onEvaluationRoot(session, undefined);
          this.onContinued(session);
        }
        this.logger.dap("client -> adapter", message, session.workspaceFolder);
      },
      onDidSendMessage: (raw: unknown) => {
        const message = object(raw) ? raw : {};
        const body = object(message.body) ? message.body : {};
        this.logger.adapterOutput(message);
        this.logger.dap("adapter -> client", message, session.workspaceFolder);
        if (message?.type === "response" && message.command === "initialize" && message.success)
          this.onCapabilities?.(session, capabilities(body.clangConstexpr));
        if (message.type === 'response' && integer(message.request_seq)) {
          const pending = pendingResumes.get(message.request_seq);
          if (pending && pending.epoch === stopEpoch && pausedStop === pending.stop) {
            pendingResumes.delete(message.request_seq);
            if (message.success === false) {
              this.onEvaluationRoot(session, pending.stop.clangConstexprEvaluationRoot);
              this.onStopped(session, pending.stop);
            } else if (message.success === true) expireStop();
          }
        }
        if (message.type !== "event") {
          return;
        }
        if (message.event === "stopped" && body.reason === "breakpoint") {
          hitBreakpoint = true;
        }
        if (message.event === "continued" || message.event === "exited" || message.event === "terminated") {
          expireStop();
          this.onEvaluationRoot(session, undefined);
          this.onContinued(session);
        }
        if (message.event === "stopped") {
          expireStop(); pausedStop = stopInfo(body);
          this.onEvaluationRoot(session,
            sourceRange(body.clangConstexprEvaluationRoot));
          this.onStopped(session, pausedStop);
        } else if (message.event === "exited") {
          exitCode = body.exitCode;
        } else if (message.event === "terminated") {
          this.onEvaluationRoot(session, undefined);
          terminated = true;
          if (exitCode === 0 && !hitBreakpoint && !disconnectRequested) {
            void vscode.window.showInformationMessage(
              "Clang constexpr evaluation completed without hitting a breakpoint.",
            );
          }
        }
      },
      onWillStopSession: () => {
        expireStop(); this.onEvaluationRoot(session, undefined); this.onContinued(session);
        this.logger.info(`Debug session stopping: ${label}`);
      },
      onError: (error) => {
        if (terminated || disconnectRequested) {
          this.logger.info(
            `Ignoring debug transport shutdown for ${label}: ${error instanceof Error ? error.message : String(error)}`,
          );
          return;
        }
        this.logger.error(`Debug adapter error for ${label}: ${errorText(error)}`);
        this.logger.show();
      },
      onExit: (code, signal) => {
        expireStop(); this.onEvaluationRoot(session, undefined); this.onContinued(session);
        const message = `Debug adapter exited for ${label}: code=${String(code)}, signal=${String(signal)}`;
        if (code !== undefined && code !== 0) {
          this.logger.error(message);
          this.logger.show();
        } else {
          this.logger.info(message);
        }
      },
    };
  }
}

async function offerFailureActions(message: string, logger: Logger) {
  logger.error(message);
  const action = await vscode.window.showErrorMessage(
    message,
    "Show Logs",
    "Open Adapter Setting",
  );
  if (action === "Show Logs") {
    logger.show();
  } else if (action === "Open Adapter Setting") {
    await vscode.commands.executeCommand(
      "workbench.action.openSettings",
      "clang-constexpr.debugAdapterPath",
    );
  }
}

async function debugCurrentFile(logger: Logger) {
  const document = activeSourceDocument();
  if (!document) {
    await offerFailureActions(
      "Open a saved C or C++ source file before running the constexpr debugger.",
      logger,
    );
    return;
  }

  const folder = vscode.workspace.getWorkspaceFolder(document.uri);
  logger.info(`Starting current-file debug command for ${document.uri.fsPath}`);
  let started;
  try {
    started = await vscode.debug.startDebugging(
      folder,
      defaultConfiguration(folder, document),
    );
  } catch (error) {
    logger.error(`Debug startup threw an exception: ${errorText(error)}`);
    await offerFailureActions(
      `The Clang constexpr debug session could not be started: ${error instanceof Error ? error.message : String(error)}`,
      logger,
    );
    return;
  }
  if (!started) {
    await offerFailureActions(
      "The Clang constexpr debug session could not be started.",
      logger,
    );
  }
}

export {
  DEBUG_TYPE, CONFIG_SECTION, DEFAULT_ADAPTER, ExtensionLogger,
  configurationFor, activeSourceDocument, errorText, offerFailureActions,
  expandAdapterPath, defaultConfiguration, debugCurrentFile,
  ConstexprDebugConfigurationProvider, ConstexprDebugAdapterDescriptorFactory,
  ConstexprDebugAdapterTrackerFactory,
};

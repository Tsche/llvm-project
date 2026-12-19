
import { DebuggerClient } from "../../protocol/client.js";

import type { ClientSession } from "./types.js";

const clients = new WeakMap<ClientSession, DebuggerClient>();

function debuggerClient(session: ClientSession) {
  let client = clients.get(session);
  if (!client) {
    client = new DebuggerClient(async (command, args): Promise<unknown> => session.customRequest(command, args));
    clients.set(session, client);
  }
  return client;
}

export { debuggerClient };

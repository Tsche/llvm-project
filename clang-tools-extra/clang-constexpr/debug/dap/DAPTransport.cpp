//===--- DAPTransport.cpp - DAP message framing --------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "DAPTransport.h"
#include "llvm/Support/Error.h"
#include "llvm/Support/raw_ostream.h"
#include <iostream>
#include <string>
#ifdef _WIN32
#include <cstdio>
#include <fcntl.h>
#include <io.h>
#endif

using namespace clang::constexpr_tools;

DAPTransport::DAPTransport() : DAPTransport(std::cin, llvm::outs()) {
#ifdef _WIN32
  _setmode(_fileno(stdin), _O_BINARY);
  _setmode(_fileno(stdout), _O_BINARY);
#endif
}

std::optional<llvm::json::Object> DAPTransport::read() {
  constexpr size_t MaxPayloadBytes = 16 * 1024 * 1024;
  constexpr size_t MaxHeaderBytes = 8192;
  std::string Line;
  size_t Length = 0;
  size_t HeaderBytes = 0;
  bool HasLength = false;
  // Bound the header itself before appending to Line; getline would allocate
  // an arbitrary amount before allowing us to reject an unterminated header.
  char Character;
  while (Input.get(Character)) {
    if (++HeaderBytes > MaxHeaderBytes)
      return std::nullopt;
    if (Character != '\n') {
      Line.push_back(Character);
      continue;
    }
    if (!Line.empty() && Line.back() == '\r')
      Line.pop_back();
    if (Line.empty())
      break;
    llvm::StringRef Header(Line);
    if (Header.consume_front_insensitive("Content-Length:")) {
      if (HasLength || Header.trim().getAsInteger(10, Length) || Length == 0 ||
          Length > MaxPayloadBytes)
        return std::nullopt;
      HasLength = true;
    }
    Line.clear();
  }
  if (!Input || !HasLength)
    return std::nullopt;
  std::string Payload(Length, '\0');
  Input.read(Payload.data(), Length);
  if (static_cast<size_t>(Input.gcount()) != Length)
    return std::nullopt;
  auto Value = llvm::json::parse(Payload);
  if (!Value) {
    llvm::consumeError(Value.takeError());
    return std::nullopt;
  }
  if (auto *Object = Value->getAsObject())
    return std::move(*Object);
  return std::nullopt;
}

void DAPTransport::send(llvm::json::Object Message) {
  std::string Payload;
  llvm::raw_string_ostream OS(Payload);
  OS << llvm::formatv("{0}", llvm::json::Value(std::move(Message)));
  OS.flush();
  Output << "Content-Length: " << Payload.size() << "\r\n\r\n" << Payload;
  Output.flush();
}

void DAPTransport::response(const llvm::json::Object &Request,
                            llvm::json::Value Body, bool Success,
                            llvm::StringRef Message) {
  llvm::json::Object Result{
      {"seq", Sequence++},
      {"type", "response"},
      {"request_seq", Request.getInteger("seq").value_or(0)},
      {"success", Success},
      {"command", Request.getString("command").value_or("")}};
  if (!Message.empty())
    Result["message"] = Message;
  if (!Body.getAsNull())
    Result["body"] = std::move(Body);
  send(std::move(Result));
}

void DAPTransport::event(llvm::StringRef Name, llvm::json::Value Body) {
  llvm::json::Object Result{
      {"seq", Sequence++}, {"type", "event"}, {"event", Name}};
  if (!Body.getAsNull())
    Result["body"] = std::move(Body);
  send(std::move(Result));
}

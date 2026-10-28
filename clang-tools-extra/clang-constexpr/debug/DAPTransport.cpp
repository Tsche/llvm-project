//===--- DAPTransport.cpp - DAP message framing --------------------------===//

#include "DAPTransport.h"
#include "llvm/Support/raw_ostream.h"
#include <iostream>
#include <string>

using namespace clang::constexpr_tools;

std::optional<llvm::json::Object> DAPTransport::read() {
  std::string Line;
  size_t Length = 0;
  while (std::getline(std::cin, Line)) {
    if (!Line.empty() && Line.back() == '\r')
      Line.pop_back();
    if (Line.empty())
      break;
    llvm::StringRef Header(Line);
    if (Header.consume_front("Content-Length: ") ||
        Header.consume_front("Content-length: "))
      if (Header.getAsInteger(10, Length))
        return std::nullopt;
  }
  if (!std::cin || Length == 0)
    return std::nullopt;
  std::string Payload(Length, '\0');
  std::cin.read(Payload.data(), Length);
  if (static_cast<size_t>(std::cin.gcount()) != Length)
    return std::nullopt;
  auto Value = llvm::json::parse(Payload);
  if (!Value)
    return std::nullopt;
  if (auto *Object = Value->getAsObject())
    return std::move(*Object);
  return std::nullopt;
}

void DAPTransport::send(llvm::json::Object Message) {
  std::string Payload;
  llvm::raw_string_ostream OS(Payload);
  OS << llvm::formatv("{0}", llvm::json::Value(std::move(Message)));
  OS.flush();
  llvm::outs() << "Content-Length: " << Payload.size() << "\r\n\r\n" << Payload;
  llvm::outs().flush();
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

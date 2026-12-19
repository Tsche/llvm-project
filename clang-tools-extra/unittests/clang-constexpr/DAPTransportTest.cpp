//===--- DAPTransportTest.cpp - Constexpr DAP framing
//----------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "DAPTransport.h"
#include "llvm/Support/raw_ostream.h"
#include "gtest/gtest.h"
#include <sstream>

using namespace clang::constexpr_tools;

namespace {
std::string frame(llvm::StringRef Payload) {
  return "Content-Length: " + std::to_string(Payload.size()) + "\r\n\r\n" +
         Payload.str();
}

TEST(DAPTransport, ReadsMultipleMessagesAndUTF8ByteLengths) {
  std::string Payload = u8"{\"seq\":1,\"command\":\"\u00e9\U0001f600\"}";
  std::istringstream Input(frame(Payload) + frame("{\"seq\":2}"));
  std::string Text;
  llvm::raw_string_ostream Output(Text);
  DAPTransport Transport(Input, Output);
  auto First = Transport.read();
  ASSERT_TRUE(First);
  EXPECT_EQ(First->getInteger("seq"), 1);
  EXPECT_EQ(First->getString("command"), u8"\u00e9\U0001f600");
  auto Second = Transport.read();
  ASSERT_TRUE(Second);
  EXPECT_EQ(Second->getInteger("seq"), 2);
  EXPECT_FALSE(Transport.read());
}

TEST(DAPTransport, AcceptsCaseInsensitiveHeadersAndAdditionalHeaders) {
  std::istringstream Input(
      "content-LENGTH:\t2 \r\nContent-Type: application/json\r\n\r\n{}");
  std::string Text;
  llvm::raw_string_ostream Output(Text);
  DAPTransport Transport(Input, Output);
  EXPECT_TRUE(Transport.read());
}

TEST(DAPTransport, MalformedFramesFailWithoutUncheckedJSONErrors) {
  for (const auto &Message :
       {std::string(), std::string("Content-Length: 2"),
        std::string("Other: 2\r\n\r\n{}"),
        std::string("Content-Length: 0\r\n\r\n"),
        std::string("Content-Length: -1\r\n\r\n"),
        std::string("Content-Length: x\r\n\r\n{}"),
        std::string("Content-Length: 18446744073709551616\r\n\r\n"),
        std::string("Content-Length: 2\r\nContent-Length: 2\r\n\r\n{}"),
        std::string("Content-Length: 4\r\n\r\n{}"), frame("{"), frame("[]"),
        frame("null")}) {
    std::istringstream Input(Message);
    std::string Text;
    llvm::raw_string_ostream Output(Text);
    DAPTransport Transport(Input, Output);
    EXPECT_FALSE(Transport.read()) << Message;
  }
}

TEST(DAPTransport, BoundsHeaderAndPayloadAllocations) {
  for (const auto &Message : {std::string("Content-Length: 16777217\r\n\r\n"),
                              std::string("Content-Length: 2\r\nX: ") +
                                  std::string(8192, 'x') + "\r\n\r\n{}",
                              std::string(8193, 'x')}) {
    std::istringstream Input(Message);
    std::string Text;
    llvm::raw_string_ostream Output(Text);
    DAPTransport Transport(Input, Output);
    EXPECT_FALSE(Transport.read());
  }
  // A header exactly at the cap remains valid.
  std::string Header = "Content-Length: 2\r\n\r\n";
  std::istringstream Input("X: " + std::string(8192 - Header.size() - 5, 'x') +
                           "\r\n" + Header + "{}");
  std::string Text;
  llvm::raw_string_ostream Output(Text);
  DAPTransport Transport(Input, Output);
  EXPECT_TRUE(Transport.read());
}

TEST(DAPTransport, SerializesResponsesAndEventsWithByteFraming) {
  std::istringstream Input;
  std::string Text;
  llvm::raw_string_ostream Output(Text);
  DAPTransport Transport(Input, Output);
  llvm::json::Object Request{{"seq", 17}, {"command", "probe"}};
  Transport.response(Request,
                     llvm::json::Object{{"value", u8"\u00e9\U0001f600"}});
  Transport.event("stopped", llvm::json::Object{{"threadId", 1}});
  Transport.response(Request, nullptr, false, "invalid handle");
  std::istringstream Encoded(Text);
  std::string Ignored;
  llvm::raw_string_ostream Sink(Ignored);
  DAPTransport Decoder(Encoded, Sink);
  auto Response = Decoder.read();
  ASSERT_TRUE(Response);
  EXPECT_EQ(Response->getInteger("seq"), 1);
  EXPECT_EQ(Response->getInteger("request_seq"), 17);
  EXPECT_EQ(Response->getBoolean("success"), true);
  ASSERT_TRUE(Response->getObject("body"));
  EXPECT_EQ(Response->getObject("body")->getString("value"),
            u8"\u00e9\U0001f600");
  auto Event = Decoder.read();
  ASSERT_TRUE(Event);
  EXPECT_EQ(Event->getInteger("seq"), 2);
  EXPECT_EQ(Event->getString("event"), "stopped");
  auto Failure = Decoder.read();
  ASSERT_TRUE(Failure);
  EXPECT_EQ(Failure->getInteger("seq"), 3);
  EXPECT_EQ(Failure->getBoolean("success"), false);
  EXPECT_EQ(Failure->getString("message"), "invalid handle");
  EXPECT_FALSE(Failure->get("body"));
}
} // namespace

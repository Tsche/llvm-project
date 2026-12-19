//===--- ObservationStoreTest.cpp - Constexpr inspection tests ------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "ObservationStore.h"
#include "gtest/gtest.h"

using namespace clang::constexpr_tools;

namespace {
TEST(ObservationStore, CompletedOpcodePreservesAttributedValues) {
  for (const char *Role : {"cached", "returned"}) {
    ObservationStore Store(2);
    ASSERT_TRUE(Store.publish(
        "p:1:0", llvm::json::Object{{"valueRole", Role}, {"value", "42"}}));
    Store.associate(1, 0, "p:1:0");
    Store.result(1, 0, "true");
    EXPECT_EQ(Store.find("p:1:0")->getString("value"), "42");
    EXPECT_EQ(Store.takeBatch().size(), 1u);
  }
}

TEST(ObservationStore, RecordLimitStillAllowsExistingRecordUpdates) {
  ObservationStore Store(1);
  EXPECT_TRUE(Store.publish("r:1", llvm::json::Object{{"status", "running"}}));
  EXPECT_FALSE(Store.publish("r:2", llvm::json::Object{{"status", "running"}}));
  EXPECT_TRUE(
      Store.publish("r:1", llvm::json::Object{{"status", "completed"}}));
  EXPECT_TRUE(Store.truncated());
  EXPECT_EQ(Store.truncation().getBoolean("records"), true);
  EXPECT_EQ(Store.find("r:1")->getString("status"), "completed");
  EXPECT_EQ(Store.takeBatch().size(), 2u);
  EXPECT_TRUE(Store.truncated());
  EXPECT_EQ(Store.truncation().getBoolean("records"), true);
}

TEST(ObservationStore, UpdateLimitSurvivesBatchDrains) {
  ObservationStore Store(1);
  for (unsigned I = 0; I != 8; ++I) {
    EXPECT_TRUE(Store.publish("r:1", llvm::json::Object{{"value", I}}));
    EXPECT_EQ(Store.takeBatch().size(), 1u);
  }
  EXPECT_FALSE(Store.publish("r:1", llvm::json::Object{{"value", 8}}));
  EXPECT_TRUE(Store.truncated());
  EXPECT_EQ(Store.truncation().getBoolean("records"), false);
  EXPECT_EQ(Store.truncation().getBoolean("updates"), true);
  EXPECT_EQ(Store.find("r:1")->getInteger("value"), 7);
}

TEST(ObservationStore, AssociationLimitIsDistinctFromRecordLimit) {
  ObservationStore Store(1);
  Store.publish("p:1", llvm::json::Object{{"status", "observed"}});
  Store.associate(1, 0, "p:1");
  Store.associate(1, 1, "p:1");
  Store.result(1, 1, "omitted");
  EXPECT_FALSE(Store.find("p:1")->getString("value"));
  Store.result(1, 0, "retained");
  EXPECT_EQ(Store.find("p:1")->getString("value"), "retained");
  EXPECT_TRUE(Store.truncated());
  EXPECT_EQ(Store.truncation().getBoolean("records"), false);
  EXPECT_EQ(Store.truncation().getBoolean("instructionAssociations"), true);
  Store.takeBatch();
  EXPECT_TRUE(Store.truncated());
}

TEST(ObservationStore, ResultsConsumeAssociationsAndOwnStrings) {
  ObservationStore Store(1);
  Store.publish("p:1", llvm::json::Object{{"status", "observed"}});
  Store.associate(1, 0, "p:1");
  std::string Value(256, 'a');
  Store.result(1, 0, Value);
  Value.assign(256, 'b');
  EXPECT_EQ(Store.find("p:1")->getString("value"), std::string(256, 'a'));
  Store.associate(1, 1, "p:1");
  Store.result(1, 1, Value);
  EXPECT_EQ(Store.find("p:1")->getString("value"), Value);
  Store.result(1, 0, "late duplicate");
  EXPECT_EQ(Store.find("p:1")->getString("value"), Value);
  EXPECT_FALSE(Store.truncated());
}

TEST(ObservationStore, RootEndRetiresOnlyItsOwnBookkeeping) {
  ObservationStore Store(2);
  Store.publish("p:1", {});
  Store.publish("p:2", {});
  ASSERT_TRUE(Store.root(1));
  Store.root(1)->Group = "outer";
  ASSERT_TRUE(Store.root(2));
  Store.root(2)->Group = "inner";
  Store.associate(1, 0, "p:1");
  Store.associate(2, 1, "p:2");
  Store.end(2);
  EXPECT_EQ(Store.root(1)->Group, "outer");
  EXPECT_TRUE(Store.root(3));
  Store.associate(3, 2, "p:2");
  Store.result(2, 1, "expired");
  EXPECT_FALSE(Store.find("p:2")->getString("value"));
  Store.result(1, 0, "outer value");
  Store.result(3, 2, "new root value");
  EXPECT_EQ(Store.find("p:1")->getString("value"), "outer value");
  EXPECT_EQ(Store.find("p:2")->getString("value"), "new root value");
  EXPECT_FALSE(Store.truncated());
}

TEST(ObservationStore, RootLimitAndCapsAreExplicit) {
  ObservationStore Store(1);
  EXPECT_TRUE(Store.root(1));
  EXPECT_FALSE(Store.root(2));
  EXPECT_EQ(Store.truncation().getBoolean("roots"), true);
  Store.end(1);
  EXPECT_TRUE(Store.root(2));
  EXPECT_TRUE(Store.truncated());
  EXPECT_EQ(Store.limits().getInteger("records"), 1);
  EXPECT_EQ(Store.limits().getInteger("updates"), 8);
  EXPECT_EQ(Store.limits().getInteger("instructionAssociations"), 1);
  EXPECT_EQ(Store.limits().getInteger("roots"), 1);
  EXPECT_EQ(Store.limits().getInteger("retainedBytes"), 16 * 1024 * 1024);
  EXPECT_EQ(Store.limits().getInteger("batchBytes"), 4 * 1024 * 1024);
}

TEST(ObservationStore, RetainedBudgetAccountsForReplacedRecords) {
  llvm::StringRef Encoded = R"({"id":"r:1","value":"a"})";
  ObservationStore Store(10, Encoded.size(), 1000);
  EXPECT_TRUE(Store.publish("r:1", llvm::json::Object{{"value", "a"}}));
  EXPECT_TRUE(Store.publish("r:1", llvm::json::Object{{"value", "b"}}));
  EXPECT_FALSE(Store.publish("r:2", llvm::json::Object{{"value", "c"}}));
  EXPECT_FALSE(Store.publish("r:1", llvm::json::Object{{"value", "longer"}}));
  EXPECT_EQ(Store.find("r:1")->getString("value"), "b");
  EXPECT_FALSE(Store.find("r:2"));
  EXPECT_EQ(Store.truncation().getBoolean("retainedBytes"), true);
  EXPECT_EQ(Store.truncation().getBoolean("batchBytes"), false);
  Store.takeBatch();
  EXPECT_TRUE(Store.publish("r:1", llvm::json::Object{{"value", "c"}}));
  EXPECT_EQ(Store.truncation().getBoolean("retainedBytes"), true);
}

TEST(ObservationStore, PendingBudgetResetsOnlyOnDrain) {
  llvm::StringRef Encoded = R"({"id":"r:1","value":"a"})";
  ObservationStore Store(10, 1000, Encoded.size() * 2);
  EXPECT_TRUE(Store.publish("r:1", llvm::json::Object{{"value", "a"}}));
  EXPECT_TRUE(Store.publish("r:1", llvm::json::Object{{"value", "b"}}));
  EXPECT_FALSE(Store.publish("r:1", llvm::json::Object{{"value", "c"}}));
  EXPECT_EQ(Store.find("r:1")->getString("value"), "b");
  EXPECT_EQ(Store.takeBatch().size(), 2u);
  EXPECT_TRUE(Store.publish("r:1", llvm::json::Object{{"value", "c"}}));
  EXPECT_EQ(Store.find("r:1")->getString("value"), "c");
  EXPECT_EQ(Store.truncation().getBoolean("retainedBytes"), false);
  EXPECT_EQ(Store.truncation().getBoolean("batchBytes"), true);
}

TEST(ObservationStore, ByteBudgetRejectionsDoNotConsumeUpdateCount) {
  llvm::StringRef Encoded = R"({"id":"r:1","value":"a"})";
  ObservationStore Store(1, Encoded.size(), Encoded.size());
  for (unsigned I = 0; I != 8; ++I) {
    EXPECT_FALSE(Store.publish("r:1", llvm::json::Object{{"value", "longer"}}));
    EXPECT_TRUE(Store.publish("r:1", llvm::json::Object{{"value", "a"}}));
    Store.takeBatch();
  }
  EXPECT_EQ(Store.truncation().getBoolean("updates"), false);
  EXPECT_FALSE(Store.publish("r:1", llvm::json::Object{{"value", "a"}}));
  EXPECT_EQ(Store.truncation().getBoolean("updates"), true);
}

TEST(ObservationStore, ByteAccountingIncludesIDEscapesAndUTF8Bytes) {
  llvm::StringRef Escaped = R"({"id":"r:1","value":"\n\""})";
  ObservationStore TooSmall(10, Escaped.size() - 1, 1000);
  EXPECT_FALSE(TooSmall.publish("r:1", llvm::json::Object{{"value", "\n\""}}));
  ObservationStore Exact(10, Escaped.size(), 1000);
  EXPECT_TRUE(Exact.publish("r:1", llvm::json::Object{{"value", "\n\""}}));
  llvm::StringRef Encoded = u8"{\"id\":\"r:1\",\"value\":\"\u00e9\U0001f600\"}";
  ObservationStore ShortUTF8(10, Encoded.size() - 1, 1000);
  EXPECT_FALSE(ShortUTF8.publish(
      "r:1", llvm::json::Object{{"value", u8"\u00e9\U0001f600"}}));
  ObservationStore UTF8(10, Encoded.size(), 1000);
  EXPECT_TRUE(
      UTF8.publish("r:1", llvm::json::Object{{"value", u8"\u00e9\U0001f600"}}));
}

TEST(ObservationStore, NewPartialReasonsPublishWithoutAcceptedRecords) {
  ObservationStore Store(1);
  ASSERT_TRUE(Store.publish("p:1", llvm::json::Object{}));
  EXPECT_EQ(Store.takeBatch().size(), 1u);
  EXPECT_FALSE(Store.hasPending());

  Store.associate(1, 0, "p:1");
  Store.associate(1, 1, "p:1");
  EXPECT_TRUE(Store.hasPending());
  EXPECT_TRUE(Store.takeBatch().empty());
  EXPECT_EQ(Store.truncation().getBoolean("instructionAssociations"), true);
  EXPECT_FALSE(Store.hasPending());

  // The same omitted association does not repeat a metadata-only batch.
  Store.associate(1, 2, "p:1");
  EXPECT_FALSE(Store.hasPending());

  // A different new reason does notify, without replacing accepted records.
  ASSERT_TRUE(Store.root(1));
  EXPECT_FALSE(Store.root(2));
  EXPECT_TRUE(Store.hasPending());
  EXPECT_TRUE(Store.takeBatch().empty());
  EXPECT_EQ(Store.truncation().getBoolean("roots"), true);
  EXPECT_EQ(Store.truncation().getBoolean("instructionAssociations"), true);
  EXPECT_FALSE(Store.hasPending());
  EXPECT_TRUE(Store.find("p:1"));
}
} // namespace

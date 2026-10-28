//===--- Trace.cpp - Constant-evaluation trace recorder ------------------===//

#include "Trace.h"
#include "ConstexprTooling/Instantiation.h"
#include "ConstexprTooling/Interpreter.h"
#include "clang/AST/ASTContext.h"
#include "clang/AST/ASTTypeTraits.h"
#include "clang/AST/Decl.h"
#include "clang/AST/DeclCXX.h"
#include "clang/AST/DeclTemplate.h"
#include "clang/AST/Expr.h"
#include "clang/AST/ExprCXX.h"
#include "clang/AST/ParentMapContext.h"
#include "clang/AST/StmtCXX.h"
#include "clang/Basic/SourceManager.h"
#include "clang/Frontend/CompilerInstance.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallString.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Support/JSON.h"
#include "llvm/Support/raw_ostream.h"
#include <cassert>
#include <initializer_list>
#include <limits>
#include <optional>
#include <set>
#include <string>
#include <utility>

using namespace clang;
using namespace clang::constexpr_tools;

namespace {
static std::string sourceKind(interp::DebugSource Source) {
  if (const Stmt *S = Source.asStmt())
    return S->getStmtClassName();
  if (const Decl *D = Source.asDecl())
    return std::string(D->getDeclKindName()) + "Decl";
  return "none";
}

static std::string sourceName(interp::DebugSource Source) {
  if (const auto *Call = dyn_cast_if_present<CallExpr>(Source.asStmt()))
    if (const FunctionDecl *Callee = Call->getDirectCallee())
      return Callee->getQualifiedNameAsString();
  if (const auto *Named = dyn_cast_if_present<NamedDecl>(Source.asDecl()))
    if (!Named->getDeclName().isEmpty())
      return Named->getQualifiedNameAsString();
  return sourceKind(Source);
}

static void addRange(llvm::json::Object &Args, SourceRange Range,
                     const SourceManager &SM) {
  if (Range.isValid())
    Range = SM.getExpansionRange(Range).getAsRange();
  if (!Range.isValid())
    return;
  PresumedLoc Begin = SM.getPresumedLoc(Range.getBegin());
  PresumedLoc End = SM.getPresumedLoc(Range.getEnd());
  if (!Begin.isValid() || !End.isValid())
    return;
  Args["file"] = Begin.getFilename();
  Args["line"] = static_cast<int64_t>(Begin.getLine());
  Args["column"] = static_cast<int64_t>(Begin.getColumn());
  Args["endLine"] = static_cast<int64_t>(End.getLine());
  Args["endColumn"] = static_cast<int64_t>(End.getColumn());
}

static void addSource(llvm::json::Object &Args, interp::DebugSource Source,
                      const SourceManager &SM) {
  Args["source"] = sourceKind(Source);
  addRange(Args, Source.getRange(), SM);
}

struct OperationInfo {
  std::string Name;
  llvm::json::Object Args;
  bool Visible = true;
  llvm::StringRef Color;
};

static OperationInfo
operationInfo(interp::DebugSource Source, uint32_t Operation,
              const std::optional<std::string> &InputValue,
              const std::optional<std::string> &CompletedValue,
              const std::optional<bool> &ConditionValue) {
  llvm::StringRef Opcode = interp::debugOperationName(Operation);
  OperationInfo Info{Opcode.str(), {}};
  Info.Args["opcodeName"] = Opcode;
  const Stmt *S = Source.asStmt();
  auto StartsWithAny = [&](std::initializer_list<llvm::StringRef> Prefixes) {
    return llvm::any_of(Prefixes, [&](llvm::StringRef Prefix) {
      return Opcode.starts_with(Prefix);
    });
  };
  bool Address = StartsWithAny({"GetPtr", "GetRef"});
  bool Load = StartsWithAny({"Load", "GetLocal", "GetParam", "GetGlobal",
                             "GetField", "GetThisField", "GetIntPtr"});
  bool Store = StartsWithAny({"Store", "Set", "Init"});
  bool Structural = StartsWithAny({"Activate", "Dup", "Pop", "FinishInit",
                                   "EndInit", "EnableLocal", "ExpandPtr"});
  std::optional<bool> BranchTaken;
  if (ConditionValue && (Opcode == "Jf" || Opcode == "Jt")) {
    BranchTaken = Opcode == "Jt" ? *ConditionValue : !*ConditionValue;
    Info.Args["condition"] = *ConditionValue;
    Info.Args["branchTaken"] = *BranchTaken;
    Info.Color = *BranchTaken ? "rail_response" : "rail_idle";
  } else if (Opcode == "Jmp") {
    BranchTaken = true;
    Info.Args["branchTaken"] = true;
    Info.Color = "rail_response";
  }

  if (const auto *E = dyn_cast_if_present<IntegerLiteral>(S)) {
    llvm::SmallString<32> Value;
    E->getValue().toString(Value, 10, false);
    Info.Name = "push";
    Info.Args["value"] = Value.str().str();
  } else if (const auto *E = dyn_cast_if_present<CXXBoolLiteralExpr>(S)) {
    Info.Name = "push";
    Info.Args["value"] = E->getValue();
  } else if (const auto *E = dyn_cast_if_present<CharacterLiteral>(S)) {
    Info.Name = "push";
    Info.Args["value"] = static_cast<int64_t>(E->getValue());
  } else if (const auto *E = dyn_cast_if_present<FloatingLiteral>(S)) {
    llvm::SmallString<32> Value;
    E->getValue().toString(Value);
    Info.Name = "push";
    Info.Args["value"] = Value.str().str();
  } else if (const auto *E = dyn_cast_if_present<StringLiteral>(S)) {
    Info.Name = "push";
    Info.Args["value"] = E->getBytes();
  } else if (const auto *E = dyn_cast_if_present<DeclRefExpr>(S)) {
    const ValueDecl *D = E->getDecl();
    if (isa<FunctionDecl>(D))
      Info.Name = "reference function";
    else if (Address)
      Info.Name = "address";
    else if (Opcode == "ArrayDecay")
      Info.Name = "decay";
    else
      Info.Name = Load ? "load" : Opcode.str();
    Info.Args["name"] = D->getNameAsString();
  } else if (const auto *E = dyn_cast_if_present<MemberExpr>(S)) {
    Info.Name = Address ? "address member"
                : Load  ? "load member"
                        : Opcode.str();
    Info.Args["name"] = E->getMemberDecl()->getNameAsString();
  } else if (isa_and_nonnull<CXXThisExpr>(S)) {
    if (Address)
      Info.Name = "address this";
    else if (Load)
      Info.Name = "load this";
    else if (Structural)
      Info.Visible = false;
  } else if (const auto *E = dyn_cast_if_present<CallExpr>(S)) {
    if (Opcode.starts_with("Call")) {
      Info.Name = "call";
      if (const FunctionDecl *Callee = E->getDirectCallee())
        Info.Args["function"] = Callee->getQualifiedNameAsString();
      else
        Info.Args["function"] = "<indirect>";
    } else if (Structural) {
      Info.Visible = false;
    }
  } else if (const auto *E = dyn_cast_if_present<BinaryOperator>(S)) {
    // The enclosing expression slice names the operator.  This point is the
    // operation performed after its operands have been evaluated.
    if (BranchTaken && (E->getOpcode() == BO_LAnd || E->getOpcode() == BO_LOr))
      Info.Name = *BranchTaken ? "short-circuit" : "evaluate rhs";
    else if (Store)
      Info.Name = "store";
    else if (Structural)
      Info.Visible = false;
    else
      Info.Name = "evaluate";
    Info.Args["operator"] = E->getOpcodeStr();
    if (CompletedValue)
      Info.Args["result"] = *CompletedValue;
  } else if (const auto *E = dyn_cast_if_present<UnaryOperator>(S)) {
    if (Store)
      Info.Name = "store";
    else if (Structural)
      Info.Visible = false;
    else
      Info.Name = "evaluate";
    Info.Args["operator"] = UnaryOperator::getOpcodeStr(E->getOpcode());
    if (CompletedValue)
      Info.Args["result"] = *CompletedValue;
  } else if (isa_and_nonnull<ReturnStmt>(S)) {
    Info.Name = "return";
    if (InputValue)
      Info.Args["value"] = *InputValue;
  } else {
    if (const auto *Subscript = dyn_cast_if_present<ArraySubscriptExpr>(S)) {
      (void)Subscript;
      if (Opcode.starts_with("ArrayElem"))
        Info.Name = "index";
      else if (Load)
        Info.Name = "load";
      else if (Structural)
        Info.Visible = false;
    } else if (isa_and_nonnull<IfStmt>(S) || isa_and_nonnull<ForStmt>(S) ||
               isa_and_nonnull<WhileStmt>(S) || isa_and_nonnull<DoStmt>(S) ||
               isa_and_nonnull<SwitchStmt>(S)) {
      if (Opcode == "Jmp")
        Info.Name = "jump";
      else if (Opcode == "Jf" || Opcode == "Jt")
        Info.Name =
            BranchTaken.value_or(false) ? "branch taken" : "branch not taken";
      else if (Structural)
        Info.Visible = false;
    } else if (Structural) {
      Info.Visible = false;
    } else if (Store) {
      Info.Name = "store";
    } else if (Load) {
      Info.Name = "load";
    }
    if (CompletedValue)
      Info.Args["result"] = *CompletedValue;
  }
  if (BranchTaken && Info.Name == Opcode.str())
    Info.Name = *BranchTaken ? "branch taken" : "branch not taken";
  if (CompletedValue)
    Info.Args["result"] = *CompletedValue;
  return Info;
}

static llvm::StringRef name(interp::DebugEvaluationKind Kind) {
  static constexpr llvm::StringLiteral Names[] = {
      "expression", "initializer", "destruction", "template-instantiation"};
  return Names[static_cast<unsigned>(Kind)];
}

static llvm::StringRef name(interp::DebugEvaluationMode Mode) {
  static constexpr llvm::StringLiteral Names[] = {
      "constant-expression", "constant-expression-unevaluated", "constant-fold",
      "ignore-side-effects", "potential-constant-expression"};
  return Names[static_cast<unsigned>(Mode)];
}

static llvm::StringRef name(interp::DebugEvaluationStatus Status) {
  static constexpr llvm::StringLiteral Names[] = {"completed", "invalid",
                                                  "aborted"};
  return Names[static_cast<unsigned>(Status)];
}

} // namespace

TraceWriter::TraceWriter(llvm::raw_ostream &OS) : OS(OS) {
  OS << "{\"traceEvents\":[\n";
  llvm::json::Object Args;
  Args["name"] = "Clang constexpr bytecode instructions";
  emit(llvm::json::Object{{"name", "process_name"},
                          {"ph", "M"},
                          {"pid", 1},
                          {"tid", 1},
                          {"args", std::move(Args)}});
}

TraceWriter::~TraceWriter() { finish(); }

void TraceWriter::emit(llvm::json::Object Event) {
  if (Event.getInteger("ts")) {
    PendingEvents.push_back(std::move(Event));
    return;
  }
  write(std::move(Event));
}

void TraceWriter::write(llvm::json::Object Event) {
  if (!FirstEvent)
    OS << ",\n";
  FirstEvent = false;
  OS << llvm::json::Value(std::move(Event));
}

void TraceWriter::emitComplete(llvm::StringRef Name, llvm::StringRef Category,
                               uint64_t Begin, uint64_t End,
                               llvm::json::Object Args, llvm::StringRef Color) {
  LastInstruction = std::max(LastInstruction, End);
  llvm::json::Object Event{
      // Trace events are buffered until the evaluation is complete. Own these
      // strings rather than retaining StringRefs into operation-local names.
      {"name", Name.str()},
      {"cat", Category.str()},
      {"ph", "X"},
      {"ts", static_cast<int64_t>(Begin)},
      {"dur", static_cast<int64_t>(std::max<uint64_t>(1, End - Begin))},
      {"pid", 1},
      {"tid", 1},
      {"args", std::move(Args)}};
  if (!Color.empty())
    Event["cname"] = Color;
  emit(std::move(Event));
}

void TraceWriter::flush() {
  auto NestingRank = [](const llvm::json::Object &Event) {
    llvm::StringRef Category = Event.getString("cat").value_or("");
    int64_t Depth = 0;
    if (const llvm::json::Object *Args = Event.getObject("args"))
      Depth = Args->getInteger("depth").value_or(0);
    if (Category == "constexpr.fold" || Category == "constexpr.evaluation" ||
        Category == "constexpr.probe")
      return int64_t{0};
    if (Category == "constexpr.template")
      if (const llvm::json::Object *Args = Event.getObject("args");
          Args && Args->getBoolean("contextual").value_or(false))
        return int64_t{-100} + Depth;
    if (Category == "constexpr.template")
      return Depth * 2;
    if (Category == "constexpr.call")
      return Depth * 2;
    if (Category == "constexpr.control")
      return Depth * 2 + 1;
    if (Category == "constexpr.expression")
      return Depth * 2 + 2;
    return std::numeric_limits<int64_t>::max();
  };
  llvm::stable_sort(PendingEvents, [&](const llvm::json::Object &LHS,
                                       const llvm::json::Object &RHS) {
    int64_t LHSTimestamp = *LHS.getInteger("ts");
    int64_t RHSTimestamp = *RHS.getInteger("ts");
    if (LHSTimestamp != RHSTimestamp)
      return LHSTimestamp < RHSTimestamp;
    // At a shared timestamp, write enclosing slices before
    // their children so trace viewers recover the stack.
    int64_t LHSDuration = LHS.getInteger("dur").value_or(0);
    int64_t RHSDuration = RHS.getInteger("dur").value_or(0);
    if (LHSDuration != RHSDuration)
      return LHSDuration > RHSDuration;
    return NestingRank(LHS) < NestingRank(RHS);
  });
  for (llvm::json::Object &Event : PendingEvents)
    write(std::move(Event));
  PendingEvents.clear();
  OS.flush();
}

void TraceWriter::finish() {
  if (Finished)
    return;
  flush();
  OS << "\n],\"metadata\":{\"clock\":\"constexpr bytecode instructions\","
        "\"unit\":\"opcode\"}}\n";
  OS.flush();
  Finished = true;
}

struct TraceRecorder::Impl {
  struct RecordedPoint {
    interp::DebugPoint Point;
    std::optional<std::string> CompletedValue;
  };

  struct RenderedPoint {
    const RecordedPoint *Recorded;
    uint64_t Begin;
    uint64_t End;
  };

  struct RecordedFrame {
    const FunctionDecl *Function;
    SourceRange CallRange;
    unsigned Depth;
    uint64_t Begin;
    uint64_t End;
  };

  struct ControlRegion {
    const Stmt *Controller;
    const Stmt *Part;
    const FunctionDecl *Function;
    llvm::StringRef Name;
    llvm::StringRef Branch;
    SourceRange Range;
    unsigned Depth;
  };

  struct RecordedControlRegion {
    ControlRegion Region;
    uint64_t Begin;
    uint64_t End;
  };

  struct ExpressionRegion {
    interp::DebugSource Source;
    const FunctionDecl *Function;
    std::string Name;
    SourceRange Range;
    unsigned Depth;
  };

  struct RecordedExpressionRegion {
    ExpressionRegion Region;
    uint64_t Begin;
    uint64_t End;
  };

  struct RecordedInstantiation {
    TemplateInstantiation Event;
    size_t PointAnchor;
  };

  struct TemplateNode {
    const Decl *Declaration = nullptr;
    SourceLocation RequiredAt;
    std::vector<TemplateNode> Children;
  };

  struct RecordedEvaluation {
    interp::DebugEvaluation Begin;
    interp::DebugEvaluation End;
    llvm::SmallVector<RecordedPoint, 16> Points;
    llvm::SmallVector<RecordedInstantiation, 2> Instantiations;
    std::vector<RecordedEvaluation> Children;
    std::optional<TemplateInstantiation> InstantiationContext;
    std::optional<bool> RequirementSatisfied;
    bool IsFold = false;
  };

  Impl(TraceWriter &Output, CompilerInstance &Compiler)
      : Output(Output), Context(Compiler.getASTContext()),
        Instantiations(Compiler, this, templateInstantiation) {}

  static void trace(void *Opaque, const interp::DebugPoint &Point) {
    auto &Self = *static_cast<Impl *>(Opaque);
    auto Current = Self.ActiveEvaluations.find(Point.EvaluationID);
    if (Current == Self.ActiveEvaluations.end())
      return;
    RecordedEvaluation &Evaluation = Current->second;

    interp::DebugPoint Spelled = Point;
    if (const auto *E = dyn_cast_if_present<Expr>(Point.Source.asStmt()))
      Spelled.Source = E->IgnoreUnlessSpelledInSource();

    Evaluation.Points.push_back({std::move(Spelled), std::nullopt});
  }

  static void pointResult(void *Opaque, unsigned, uint64_t Instruction,
                          uint64_t, llvm::StringRef Value) {
    auto &Self = *static_cast<Impl *>(Opaque);
    for (unsigned ID : llvm::reverse(Self.EvaluationStack)) {
      auto Current = Self.ActiveEvaluations.find(ID);
      if (Current == Self.ActiveEvaluations.end())
        continue;
      for (RecordedPoint &Point : llvm::reverse(Current->second.Points)) {
        if (Point.Point.Instruction == Instruction) {
          Point.CompletedValue = Value.str();
          return;
        }
      }
    }
  }

  static void evaluation(void *Opaque,
                         const interp::DebugEvaluation &Evaluation) {
    auto &Self = *static_cast<Impl *>(Opaque);
    if (Evaluation.Phase == interp::DebugEvaluationPhase::Begin) {
      interp::DebugEvaluation Contextual = Evaluation;
      std::optional<TemplateInstantiation> Instantiation =
          Self.Instantiations.activeContext(Evaluation.Source);
      if (Instantiation) {
        Contextual.RequiredAt = Instantiation->RequiredAt;
        Contextual.Kind = interp::DebugEvaluationKind::TemplateInstantiation;
        for (const auto &[Declaration, RequiredAt] : Instantiation->Stack) {
          Self.ContextInstantiations.insert(
              {Declaration, RequiredAt.getRawEncoding()});
          llvm::erase_if(Self.PendingInstantiations,
                         [&](const TemplateInstantiation &Pending) {
                           return Pending.Declaration == Declaration &&
                                  Pending.RequiredAt == RequiredAt;
                         });
        }
      }
      Self.Instantiations.beginEvaluation(Evaluation.ID, Contextual.RequiredAt,
                                          Contextual.Source.getRange());
      if (Self.EvaluationStack.empty())
        // Template events are aggregated for the whole translation unit so
        // repeated callbacks under one instantiation site form one tree.
        Self.flushPendingEvaluation();
      RecordedEvaluation &Current = Self.ActiveEvaluations[Evaluation.ID];
      Current.Begin = Contextual;
      Current.InstantiationContext = std::move(Instantiation);
      Current.IsFold =
          !Evaluation.HasDiagnostics &&
          Evaluation.Mode !=
              interp::DebugEvaluationMode::PotentialConstantExpression &&
          Evaluation.Mode !=
              interp::DebugEvaluationMode::ConstantExpressionUnevaluated;
      Self.EvaluationStack.push_back(Evaluation.ID);
      return;
    }

    Self.Instantiations.endEvaluation(Evaluation.ID);
    auto Current = Self.ActiveEvaluations.find(Evaluation.ID);
    if (Current == Self.ActiveEvaluations.end())
      return;
    RecordedEvaluation Completed = std::move(Current->second);
    Self.ActiveEvaluations.erase(Current);
    Completed.End = Evaluation;
    auto StackPosition = llvm::find(Self.EvaluationStack, Evaluation.ID);
    if (StackPosition != Self.EvaluationStack.end())
      Self.EvaluationStack.erase(StackPosition);

    if (!Self.EvaluationStack.empty()) {
      auto Parent = Self.ActiveEvaluations.find(Self.EvaluationStack.back());
      if (Parent != Self.ActiveEvaluations.end())
        Parent->second.Children.push_back(std::move(Completed));
      return;
    }

    if (Completed.IsFold) {
      if (Completed.End.Status == interp::DebugEvaluationStatus::Completed &&
          llvm::none_of(Self.Folds, [&](const RecordedEvaluation &Fold) {
            return sameFold(Fold, Completed);
          })) {
        Self.printFold(Completed);
        Self.Folds.push_back(std::move(Completed));
      }
    } else {
      Self.PendingEvaluation = std::move(Completed);
    }
  }

  static void templateInstantiation(void *Opaque,
                                    const TemplateInstantiation &Event) {
    auto &Self = *static_cast<Impl *>(Opaque);
    if (Self.ContextInstantiations.erase(
            {Event.Declaration, Event.RequiredAt.getRawEncoding()}))
      return;
    if (Event.RequiredByEvaluation != 0) {
      auto Current = Self.ActiveEvaluations.find(Event.RequiredByEvaluation);
      if (Current != Self.ActiveEvaluations.end()) {
        Current->second.Instantiations.push_back(
            {Event, Current->second.Points.size()});
        return;
      }
    }
    Self.flushPendingEvaluation();
    Self.PendingInstantiations.push_back(Event);
  }

  static TemplateNode &findOrAddNode(std::vector<TemplateNode> &Nodes,
                                     const Decl *Declaration,
                                     SourceLocation RequiredAt) {
    auto Existing = llvm::find_if(Nodes, [&](const TemplateNode &Node) {
      return Node.Declaration == Declaration && Node.RequiredAt == RequiredAt;
    });
    if (Existing != Nodes.end())
      return *Existing;
    Nodes.push_back({Declaration, RequiredAt, {}});
    return Nodes.back();
  }

  std::vector<TemplateNode>
  buildInstantiationForest(llvm::ArrayRef<TemplateInstantiation> Events) {
    std::vector<TemplateNode> Roots;
    for (const TemplateInstantiation &Event : Events) {
      std::vector<TemplateNode> *Level = &Roots;
      if (Event.Stack.empty()) {
        findOrAddNode(*Level, Event.Declaration, Event.RequiredAt);
        continue;
      }
      for (const auto &[Declaration, RequiredAt] : Event.Stack) {
        TemplateNode &Node = findOrAddNode(*Level, Declaration, RequiredAt);
        Level = &Node.Children;
      }
    }
    return Roots;
  }

  static uint64_t instantiationCost(const TemplateNode &Node) {
    uint64_t Cost = 1;
    for (const TemplateNode &Child : Node.Children)
      Cost += instantiationCost(Child);
    return Cost;
  }

  uint64_t emitTemplateNode(const TemplateNode &Node, uint64_t Begin,
                            unsigned Depth, unsigned EvaluationID = 0) {
    interp::DebugSource Source(Node.Declaration);
    const SourceManager &SM = Context.getSourceManager();
    llvm::json::Object Args;
    Args["source"] =
        Node.Declaration ? sourceKind(Source) : "TemplateInstantiation";
    addRange(Args, SourceRange(Node.RequiredAt), SM);
    llvm::json::Object Definition;
    addRange(Definition, Source.getRange(), SM);
    if (!Definition.empty())
      Args["definition"] = std::move(Definition);
    Args["kind"] = "template-instantiation";
    Args["depth"] = static_cast<int64_t>(Depth);
    Args["id"] = static_cast<int64_t>(++NextInstantiationID);
    if (EvaluationID != 0)
      Args["evaluation"] = static_cast<int64_t>(EvaluationID);
    uint64_t End = Begin + instantiationCost(Node);
    Output.emitComplete(Node.Declaration ? sourceName(Source)
                                         : "template instantiation",
                        "constexpr.template", Begin, End, std::move(Args));
    uint64_t Cursor = Begin + 1;
    for (const TemplateNode &Child : Node.Children)
      Cursor = emitTemplateNode(Child, Cursor, Depth + 1, EvaluationID);
    return End;
  }

  void
  emitTemplateInstantiations(llvm::ArrayRef<TemplateInstantiation> Events) {
    std::vector<TemplateNode> Roots = buildInstantiationForest(Events);
    uint64_t Cursor = Output.currentInstruction();
    for (const TemplateNode &Root : Roots)
      Cursor = emitTemplateNode(Root, Cursor, 0);
  }

  void emitInstantiationContext(const RecordedEvaluation &Evaluation,
                                uint64_t Begin, uint64_t End) {
    if (!Evaluation.InstantiationContext)
      return;
    const SourceManager &SM = Context.getSourceManager();
    unsigned Depth = 0;
    for (const auto &[Declaration, RequiredAt] :
         Evaluation.InstantiationContext->Stack) {
      interp::DebugSource Source(Declaration);
      llvm::json::Object Args;
      Args["source"] = sourceKind(Source);
      addRange(Args, SourceRange(RequiredAt), SM);
      llvm::json::Object Definition;
      addRange(Definition, Source.getRange(), SM);
      if (!Definition.empty())
        Args["definition"] = std::move(Definition);
      Args["kind"] = "template-instantiation";
      Args["contextual"] = true;
      Args["depth"] = static_cast<int64_t>(Depth++);
      Args["id"] = static_cast<int64_t>(++NextInstantiationID);
      Args["evaluation"] = static_cast<int64_t>(Evaluation.Begin.ID);
      Output.emitComplete(sourceName(Source), "constexpr.template", Begin, End,
                          std::move(Args));
    }
  }

  interp::DebugEvaluation spell(interp::DebugEvaluation Evaluation) const {
    if (const auto *E = dyn_cast_if_present<Expr>(Evaluation.Source.asStmt()))
      Evaluation.Source = E->IgnoreUnlessSpelledInSource();
    return Evaluation;
  }

  interp::DebugSource findEvaluationContext(interp::DebugSource Source) {
    const Stmt *S = Source.asStmt();
    if (!S)
      return Source;
    llvm::SmallVector<DynTypedNode, 8> Worklist;
    llvm::append_range(Worklist, Context.getParents(*S));
    while (!Worklist.empty()) {
      DynTypedNode Node = Worklist.pop_back_val();
      if (const auto *D = Node.get<StaticAssertDecl>())
        return D;
      if (const auto *D = Node.get<ExplicitInstantiationDecl>())
        return D;
      if (const auto *D = Node.get<NonTypeTemplateParmDecl>())
        return D;
      llvm::append_range(Worklist, Context.getParents(Node));
    }
    return Source;
  }

  void applyEvaluationContext(RecordedEvaluation &Evaluation,
                              bool IncludeStaticAssert) {
    interp::DebugSource Source = findEvaluationContext(Evaluation.Begin.Source);
    if (!IncludeStaticAssert &&
        isa_and_nonnull<StaticAssertDecl>(Source.asDecl()))
      return;
    Evaluation.Begin.Source = Source;
    Evaluation.End.Source = Source;
    if (isa_and_nonnull<ExplicitInstantiationDecl>(Source.asDecl()) ||
        isa_and_nonnull<NonTypeTemplateParmDecl>(Source.asDecl()))
      Evaluation.Begin.Kind =
          interp::DebugEvaluationKind::TemplateInstantiation;
  }

  static bool matches(const RecordedEvaluation &Fold,
                      llvm::ArrayRef<RecordedPoint> Points, size_t Start) {
    if (Fold.Points.empty() || Start + Fold.Points.size() > Points.size())
      return false;
    unsigned FoldDepth = Fold.Points.front().Point.Depth;
    unsigned PointDepth = Points[Start].Point.Depth;
    for (size_t I = 0; I != Fold.Points.size(); ++I) {
      if (Fold.Points[I].Point.Source != Points[Start + I].Point.Source ||
          Fold.Points[I].Point.Operation != Points[Start + I].Point.Operation ||
          Fold.Points[I].Point.Depth - FoldDepth !=
              Points[Start + I].Point.Depth - PointDepth)
        return false;
    }
    return true;
  }

  static void attachResult(RecordedEvaluation &Evaluation) {
    if (!Evaluation.End.Value)
      return;
    for (auto Point = Evaluation.Points.rbegin();
         Point != Evaluation.Points.rend(); ++Point) {
      if (Point->Point.Source == Evaluation.Begin.Source) {
        Point->CompletedValue = Evaluation.End.Value;
        return;
      }
    }
  }

  static bool sameFold(const RecordedEvaluation &LHS,
                       const RecordedEvaluation &RHS) {
    if (!LHS.End.Value || LHS.End.Value != RHS.End.Value ||
        LHS.Begin.Source != RHS.Begin.Source ||
        LHS.Points.size() != RHS.Points.size())
      return false;
    if (LHS.Points.empty())
      return true;
    unsigned LHSDepth = LHS.Points.front().Point.Depth;
    unsigned RHSDepth = RHS.Points.front().Point.Depth;
    for (size_t I = 0; I != LHS.Points.size(); ++I)
      if (LHS.Points[I].Point.Source != RHS.Points[I].Point.Source ||
          LHS.Points[I].Point.Operation != RHS.Points[I].Point.Operation ||
          LHS.Points[I].Point.Depth - LHSDepth !=
              RHS.Points[I].Point.Depth - RHSDepth)
        return false;
    return true;
  }

  void emitEvaluation(const RecordedEvaluation &Evaluation, bool IsFold,
                      uint64_t Begin, uint64_t End) {
    const SourceManager &SM = Context.getSourceManager();
    llvm::json::Object Args;
    addSource(Args, Evaluation.Begin.Source, SM);
    Args["id"] = static_cast<int64_t>(Evaluation.Begin.ID);
    Args["kind"] = name(Evaluation.Begin.Kind);
    Args["mode"] = name(Evaluation.Begin.Mode);
    Args["status"] = name(Evaluation.End.Status);
    if (Evaluation.End.Value)
      Args["value"] = *Evaluation.End.Value;
    if (Evaluation.RequirementSatisfied)
      Args["outcome"] = *Evaluation.RequirementSatisfied ? "passed" : "failed";
    llvm::json::Object RequiredAt;
    addRange(RequiredAt, SourceRange(Evaluation.Begin.RequiredAt), SM);
    if (!RequiredAt.empty())
      Args["requiredAt"] = std::move(RequiredAt);
    llvm::StringRef Category = "constexpr.evaluation";
    if (IsFold)
      Category = "constexpr.fold";
    else if (Evaluation.Begin.Mode ==
                 interp::DebugEvaluationMode::PotentialConstantExpression ||
             Evaluation.Begin.Mode ==
                 interp::DebugEvaluationMode::ConstantExpressionUnevaluated)
      Category = "constexpr.probe";
    Output.emitComplete(sourceName(Evaluation.Begin.Source), Category, Begin,
                        End, std::move(Args));
  }

  void emitPoint(const RecordedPoint &Recorded, uint64_t Begin, uint64_t End) {
    const interp::DebugPoint &Point = Recorded.Point;
    // ReturnStmt is a semantic container for evaluation of its operand.  Its
    // interpreter return opcode extends that container but is not another
    // useful child operation in the expression tree.
    if (isa_and_nonnull<ReturnStmt>(Point.Source.asStmt()))
      return;
    OperationInfo Info =
        operationInfo(Point.Source, Point.Operation, Point.InputValue,
                      Recorded.CompletedValue, Point.ConditionValue);
    if (!Info.Visible)
      return;
    if (Point.RecalledValue) {
      Info.Name = "recall " + sourceName(Point.Source);
      Info.Args["action"] = "recall";
      Info.Args["value"] = *Point.RecalledValue;
    }
    addSource(Info.Args, Point.Source, Context.getSourceManager());
    Info.Args["evaluation"] = static_cast<int64_t>(Point.EvaluationID);
    Info.Args["depth"] = static_cast<int64_t>(Point.Depth);
    if (Point.Operation != interp::DebugPoint::NoOperation)
      Info.Args["opcode"] = static_cast<int64_t>(Point.Operation);
    Output.emitComplete(Info.Name, "constexpr.operation", Begin, End,
                        std::move(Info.Args), Info.Color);
  }

  void emitFrames(llvm::ArrayRef<RenderedPoint> Points, uint64_t End) {
    llvm::SmallVector<RecordedFrame, 8> Open;
    llvm::SmallVector<RecordedFrame, 16> Frames;
    for (const RenderedPoint &Rendered : Points) {
      const interp::DebugPoint &Point = Rendered.Recorded->Point;
      while (!Open.empty() && (Open.back().Depth > Point.Depth ||
                               (Open.back().Depth == Point.Depth &&
                                Open.back().Function != Point.Function))) {
        Open.back().End = Rendered.Begin;
        Frames.push_back(Open.pop_back_val());
      }
      if (Open.empty() || Open.back().Depth < Point.Depth)
        Open.push_back({Point.Function, Point.CallRange, Point.Depth,
                        Rendered.Begin, Rendered.Begin});
    }
    while (!Open.empty()) {
      Open.back().End = End;
      Frames.push_back(Open.pop_back_val());
    }

    llvm::sort(Frames, [](const RecordedFrame &LHS, const RecordedFrame &RHS) {
      if (LHS.Begin != RHS.Begin)
        return LHS.Begin < RHS.Begin;
      return LHS.End > RHS.End;
    });
    for (const RecordedFrame &Frame : Frames) {
      llvm::json::Object Args;
      Args["depth"] = static_cast<int64_t>(Frame.Depth);
      addRange(Args, Frame.CallRange, Context.getSourceManager());
      llvm::StringRef FrameName = "<interpreter frame>";
      std::string QualifiedName;
      if (Frame.Function) {
        QualifiedName = Frame.Function->getQualifiedNameAsString();
        FrameName = QualifiedName;
        Args["function"] = QualifiedName;
      }
      Output.emitComplete(FrameName, "constexpr.call", Frame.Begin, Frame.End,
                          std::move(Args));
    }
  }

  static std::optional<std::string>
  expressionRegionName(interp::DebugSource Source) {
    const Stmt *S = Source.asStmt();
    const Decl *D = Source.asDecl();
    if (const auto *Variable = dyn_cast_if_present<VarDecl>(D))
      return Variable->getName().empty()
                 ? "initialize variable"
                 : "initialize " + Variable->getNameAsString();
    if (const auto *Constructor = dyn_cast_if_present<CXXConstructorDecl>(D))
      return "constructor " + Constructor->getQualifiedNameAsString();
    if (!S)
      return std::nullopt;
    if (isa<ReturnStmt>(S))
      return "return";
    // Control statements have their own enclosing regions.  Adding another
    // expression region for their condition obscures the actual expression
    // tree (for -> < -> operands -> evaluate).
    if (isa<IfStmt, ForStmt, WhileStmt, DoStmt, SwitchStmt>(S))
      return std::nullopt;
    if (const auto *Binary = dyn_cast<BinaryOperator>(S)) {
      std::string Operator = Binary->getOpcodeStr().str();
      return Binary->isAssignmentOp() ? "assign " + Operator : Operator;
    }
    if (const auto *Unary = dyn_cast<UnaryOperator>(S))
      return UnaryOperator::getOpcodeStr(Unary->getOpcode()).str();
    if (isa<AbstractConditionalOperator>(S))
      return "conditional expression";
    if (const auto *Call = dyn_cast<CallExpr>(S)) {
      if (const FunctionDecl *Callee = Call->getDirectCallee())
        return "call " + Callee->getQualifiedNameAsString();
      return "indirect call";
    }
    if (const auto *Construct = dyn_cast<CXXConstructExpr>(S))
      return "construct " + Construct->getType().getAsString();
    if (isa<ArraySubscriptExpr>(S))
      return "subscript";
    if (const auto *Member = dyn_cast<MemberExpr>(S))
      return "member " + Member->getMemberDecl()->getNameAsString();
    if (const auto *Cast = dyn_cast<ExplicitCastExpr>(S))
      return "cast to " + Cast->getType().getAsString();
    if (isa<InitListExpr>(S))
      return "initializer list";
    if (isa<CXXNewExpr>(S))
      return "new expression";
    if (isa<CXXDeleteExpr>(S))
      return "delete expression";
    if (isa<CXXNoexceptExpr>(S))
      return "noexcept expression";
    return std::nullopt;
  }

  bool exactStmtPath(const Stmt *Current, const Stmt *Target,
                     llvm::SmallVectorImpl<const Stmt *> &Path) const {
    if (!Current)
      return false;
    Path.push_back(Current);
    if (Current == Target)
      return true;
    for (const Stmt *Child : Current->children())
      if (exactStmtPath(Child, Target, Path))
        return true;
    Path.pop_back();
    return false;
  }

  bool rangeStmtPath(const Stmt *Current, SourceRange Target,
                     llvm::SmallVectorImpl<const Stmt *> &Path) const {
    if (!Current || !containsRange(Current->getSourceRange(), Target))
      return false;

    Path.push_back(Current);
    llvm::SmallVector<const Stmt *, 16> BestChildPath;
    for (const Stmt *Child : Current->children()) {
      llvm::SmallVector<const Stmt *, 16> Candidate;
      if (rangeStmtPath(Child, Target, Candidate) &&
          Candidate.size() > BestChildPath.size())
        BestChildPath = std::move(Candidate);
    }
    llvm::append_range(Path, BestChildPath);
    return true;
  }

  llvm::SmallVector<const Stmt *, 16>
  statementPath(const interp::DebugPoint &Point) const {
    llvm::SmallVector<const Stmt *, 16> Path;
    const Stmt *Target = Point.Source.asStmt();
    SourceRange TargetRange = Point.Source.getRange();
    const FunctionDecl *Definition = nullptr;
    const Stmt *Body =
        Point.Function ? Point.Function->getBody(Definition) : nullptr;
    const FunctionDecl *Pattern =
        Point.Function ? Point.Function->getTemplateInstantiationPattern()
                       : nullptr;
    const FunctionDecl *PatternDefinition = nullptr;
    const Stmt *PatternBody =
        Pattern ? Pattern->getBody(PatternDefinition) : nullptr;
    if (TargetRange.isInvalid() || (!Body && !PatternBody))
      return Path;

    // Prefer pointer identity for normal AST nodes.  Instantiated template
    // bytecode can refer back to a corresponding node in the template pattern;
    // in that case reconstruct the deepest containing path by source range.
    if (Target)
      if ((Body && exactStmtPath(Body, Target, Path)) ||
          (PatternBody && PatternBody != Body &&
           exactStmtPath(PatternBody, Target, Path)))
        return Path;
    llvm::SmallVector<const Stmt *, 16> InstantiatedPath;
    llvm::SmallVector<const Stmt *, 16> PatternPath;
    if (Body)
      rangeStmtPath(Body, TargetRange, InstantiatedPath);
    if (PatternBody && PatternBody != Body)
      rangeStmtPath(PatternBody, TargetRange, PatternPath);
    Path = PatternPath.size() > InstantiatedPath.size()
               ? std::move(PatternPath)
               : std::move(InstantiatedPath);
    return Path;
  }

  llvm::SmallVector<ExpressionRegion, 8>
  expressionPath(const interp::DebugPoint &Point) const {
    llvm::SmallVector<ExpressionRegion, 8> Path;
    if (!Point.Source)
      return Path;
    llvm::SmallVector<const Stmt *, 16> Statements = statementPath(Point);
    if (!Statements.empty()) {
      for (const Stmt *S : Statements)
        if (std::optional<std::string> Name = expressionRegionName(S))
          Path.push_back({S, Point.Function, std::move(*Name),
                          S->getSourceRange(), Point.Depth});
      if (Point.Source.asDecl())
        if (std::optional<std::string> Name =
                expressionRegionName(Point.Source))
          Path.push_back({Point.Source, Point.Function, std::move(*Name),
                          Point.Source.getRange(), Point.Depth});
      return Path;
    }
    DynTypedNode Current = Point.Source.asStmt()
                               ? DynTypedNode::create(*Point.Source.asStmt())
                               : DynTypedNode::create(*Point.Source.asDecl());
    while (true) {
      interp::DebugSource Source;
      if (const Stmt *S = Current.get<Stmt>())
        Source = S;
      else if (const Decl *D = Current.get<Decl>())
        Source = D;
      else
        break;
      if (std::optional<std::string> Name = expressionRegionName(Source))
        Path.push_back({Source, Point.Function, std::move(*Name),
                        Source.getRange(), Point.Depth});
      if (isa_and_nonnull<FunctionDecl>(Source.asDecl()))
        break;
      std::optional<DynTypedNode> Parent = semanticParent(Current);
      if (!Parent)
        break;
      Current = *Parent;
    }
    std::reverse(Path.begin(), Path.end());
    return Path;
  }

  static bool sameExpressionRegion(const ExpressionRegion &LHS,
                                   const ExpressionRegion &RHS) {
    return LHS.Source == RHS.Source && LHS.Function == RHS.Function &&
           LHS.Depth == RHS.Depth;
  }

  bool containsRange(SourceRange Outer, SourceRange Inner) const {
    if (Outer.isInvalid() || Inner.isInvalid())
      return false;
    const SourceManager &SM = Context.getSourceManager();
    Outer = SM.getExpansionRange(Outer).getAsRange();
    Inner = SM.getExpansionRange(Inner).getAsRange();
    return SM.isWrittenInSameFile(Outer.getBegin(), Inner.getBegin()) &&
           SM.isWrittenInSameFile(Outer.getEnd(), Inner.getEnd()) &&
           !SM.isBeforeInTranslationUnit(Inner.getBegin(), Outer.getBegin()) &&
           !SM.isBeforeInTranslationUnit(Outer.getEnd(), Inner.getEnd());
  }

  uint64_t rangeWidth(SourceRange Range) const {
    if (Range.isInvalid())
      return std::numeric_limits<uint64_t>::max();
    const SourceManager &SM = Context.getSourceManager();
    Range = SM.getExpansionRange(Range).getAsRange();
    if (!SM.isWrittenInSameFile(Range.getBegin(), Range.getEnd()))
      return std::numeric_limits<uint64_t>::max();
    return SM.getFileOffset(Range.getEnd()) -
           SM.getFileOffset(Range.getBegin());
  }

  std::optional<DynTypedNode>
  semanticParent(const DynTypedNode &Current) const {
    SourceRange ChildRange;
    if (const Stmt *S = Current.get<Stmt>())
      ChildRange = S->getSourceRange();
    else if (const Decl *D = Current.get<Decl>())
      ChildRange = D->getSourceRange();

    std::optional<DynTypedNode> Best;
    uint64_t BestWidth = std::numeric_limits<uint64_t>::max();
    for (DynTypedNode Parent : Context.getParents(Current)) {
      SourceRange ParentRange;
      if (const Stmt *S = Parent.get<Stmt>())
        ParentRange = S->getSourceRange();
      else if (const Decl *D = Parent.get<Decl>())
        ParentRange = D->getSourceRange();
      else
        continue;
      // A substituted node can have parents in both the pattern and an
      // instantiated tree.  Pick its closest containing parent, rather than
      // whichever ParentMapContext happens to return first.
      if (!containsRange(ParentRange, ChildRange))
        continue;
      uint64_t Width = rangeWidth(ParentRange);
      if (!Best || Width < BestWidth ||
          (Width == BestWidth && Parent.get<Stmt>() && !Best->get<Stmt>())) {
        Best = Parent;
        BestWidth = Width;
      }
    }
    return Best;
  }

  void emitExpressionRegions(llvm::ArrayRef<RenderedPoint> Points,
                             uint64_t End) {
    llvm::SmallVector<RecordedExpressionRegion, 8> Open;
    llvm::SmallVector<RecordedExpressionRegion, 32> Regions;
    for (const RenderedPoint &Rendered : Points) {
      llvm::SmallVector<ExpressionRegion, 8> Desired =
          expressionPath(Rendered.Recorded->Point);
      llvm::SmallVector<ExpressionRegion, 8> Inherited;
      for (const RecordedExpressionRegion &Region : Open)
        if (Region.Region.Depth < Rendered.Recorded->Point.Depth)
          Inherited.push_back(Region.Region);
      llvm::append_range(Inherited, Desired);
      Desired = std::move(Inherited);

      size_t Common = 0;
      while (Common != Open.size() && Common != Desired.size() &&
             sameExpressionRegion(Open[Common].Region, Desired[Common]))
        ++Common;
      while (Open.size() != Common) {
        Open.back().End = Rendered.Begin;
        Regions.push_back(std::move(Open.back()));
        Open.pop_back();
      }
      for (; Common != Desired.size(); ++Common)
        Open.push_back(
            {std::move(Desired[Common]), Rendered.Begin, Rendered.Begin});
    }
    while (!Open.empty()) {
      Open.back().End = End;
      Regions.push_back(std::move(Open.back()));
      Open.pop_back();
    }

    for (const RecordedExpressionRegion &Recorded : Regions) {
      const ExpressionRegion &Region = Recorded.Region;
      llvm::json::Object Args;
      Args["depth"] = static_cast<int64_t>(Region.Depth);
      Args["source"] = sourceKind(Region.Source);
      addRange(Args, Region.Range, Context.getSourceManager());
      Output.emitComplete(Region.Name, "constexpr.expression", Recorded.Begin,
                          Recorded.End, std::move(Args));
    }
  }

  const SwitchCase *activeSwitchCase(const SwitchStmt *Switch,
                                     SourceLocation Location) const {
    if (Location.isInvalid())
      return nullptr;
    const SourceManager &SM = Context.getSourceManager();
    SourceLocation Point = SM.getExpansionLoc(Location);
    const SwitchCase *Best = nullptr;
    for (const SwitchCase *Case = Switch->getSwitchCaseList(); Case;
         Case = Case->getNextSwitchCase()) {
      SourceLocation Candidate = SM.getExpansionLoc(Case->getBeginLoc());
      if (!SM.isWrittenInSameFile(Point, Candidate) ||
          SM.isBeforeInTranslationUnit(Point, Candidate))
        continue;
      if (!Best || SM.isBeforeInTranslationUnit(
                       SM.getExpansionLoc(Best->getBeginLoc()), Candidate))
        Best = Case;
    }
    return Best;
  }

  static void appendWholeControl(const Stmt *S, const interp::DebugPoint &Point,
                                 llvm::SmallVectorImpl<ControlRegion> &Path) {
    llvm::StringRef Name;
    if (isa<IfStmt>(S))
      Name = "if";
    else if (isa<ForStmt>(S))
      Name = "for";
    else if (isa<WhileStmt>(S))
      Name = "while";
    else if (isa<DoStmt>(S))
      Name = "do while";
    else if (isa<CXXForRangeStmt>(S))
      Name = "range for";
    else if (isa<SwitchStmt>(S))
      Name = "switch";
    else if (const auto *Fold = dyn_cast<CXXFoldExpr>(S)) {
      if (Fold->getOperator() == BO_LAnd)
        Name = "fold &&";
      else if (Fold->getOperator() == BO_LOr)
        Name = "fold ||";
      else
        return;
    } else if (isa<ArrayInitLoopExpr>(S))
      Name = "array initialization";
    else
      return;
    Path.push_back(
        {S, S, Point.Function, Name, {}, S->getSourceRange(), Point.Depth});
  }

  void appendControl(const Stmt *Parent, const Stmt *Child,
                     const interp::DebugPoint &Point,
                     llvm::SmallVectorImpl<ControlRegion> &Path) const {
    if (const auto *If = dyn_cast<IfStmt>(Parent)) {
      appendWholeControl(If, Point, Path);
      return;
    }
    if (const auto *For = dyn_cast<ForStmt>(Parent)) {
      appendWholeControl(For, Point, Path);
      return;
    }
    if (const auto *While = dyn_cast<WhileStmt>(Parent)) {
      appendWholeControl(While, Point, Path);
      return;
    }
    if (const auto *Do = dyn_cast<DoStmt>(Parent)) {
      appendWholeControl(Do, Point, Path);
      return;
    }
    if (const auto *Range = dyn_cast<CXXForRangeStmt>(Parent)) {
      appendWholeControl(Range, Point, Path);
      return;
    }
    if (isa<CXXFoldExpr, ArrayInitLoopExpr>(Parent)) {
      appendWholeControl(Parent, Point, Path);
      return;
    }
    if (const auto *Switch = dyn_cast<SwitchStmt>(Parent)) {
      if (Child == Switch->getBody()) {
        bool HasCase = llvm::any_of(Path, [](const ControlRegion &Region) {
          return isa<SwitchCase>(Region.Controller);
        });
        if (!HasCase)
          if (const SwitchCase *Case =
                  activeSwitchCase(Switch, Point.Source.getLoc()))
            Path.push_back({Case, Case, Point.Function,
                            isa<CaseStmt>(Case) ? "case" : "default", "case",
                            Case->getSourceRange(), Point.Depth});
      }
      appendWholeControl(Switch, Point, Path);
      return;
    }
    if (const auto *Case = dyn_cast<SwitchCase>(Parent)) {
      Path.push_back({Case, Case, Point.Function,
                      isa<CaseStmt>(Case) ? "case" : "default", "case",
                      Case->getSourceRange(), Point.Depth});
      return;
    }
    if (const auto *Conditional =
            dyn_cast<AbstractConditionalOperator>(Parent)) {
      if (Child == Conditional->getTrueExpr())
        Path.push_back({Conditional, Child, Point.Function, "?: true", "true",
                        Child->getSourceRange(), Point.Depth});
      else if (Child == Conditional->getFalseExpr())
        Path.push_back({Conditional, Child, Point.Function, "?: false", "false",
                        Child->getSourceRange(), Point.Depth});
      return;
    }
    if (const auto *Choose = dyn_cast<ChooseExpr>(Parent)) {
      if (Child == Choose->getChosenSubExpr())
        Path.push_back({Choose, Child, Point.Function, "choose expression",
                        Child == Choose->getLHS() ? "true" : "false",
                        Child->getSourceRange(), Point.Depth});
      return;
    }
    if (const auto *Try = dyn_cast<CXXTryStmt>(Parent)) {
      if (Child == Try->getTryBlock())
        Path.push_back({Try, Child, Point.Function, "try", "try",
                        Child->getSourceRange(), Point.Depth});
      return;
    }
    if (const auto *Catch = dyn_cast<CXXCatchStmt>(Parent)) {
      Path.push_back({Catch, Catch, Point.Function, "catch", "catch",
                      Catch->getSourceRange(), Point.Depth});
      return;
    }
  }

  llvm::SmallVector<ControlRegion, 8>
  controlPath(const interp::DebugPoint &Point) const {
    llvm::SmallVector<ControlRegion, 8> Path;
    const Stmt *Current = Point.Source.asStmt();
    llvm::SmallVector<const Stmt *, 16> Statements = statementPath(Point);
    if (!Statements.empty()) {
      appendWholeControl(Statements.back(), Point, Path);
      for (size_t I = Statements.size(); I > 1; --I)
        appendControl(Statements[I - 2], Statements[I - 1], Point, Path);
      std::reverse(Path.begin(), Path.end());
      return Path;
    }
    if (!Current)
      return Path;
    appendWholeControl(Current, Point, Path);
    while (true) {
      std::optional<DynTypedNode> ParentNode =
          semanticParent(DynTypedNode::create(*Current));
      const Stmt *Parent = ParentNode ? ParentNode->get<Stmt>() : nullptr;
      if (!Parent)
        break;
      appendControl(Parent, Current, Point, Path);
      Current = Parent;
    }
    std::reverse(Path.begin(), Path.end());
    return Path;
  }

  static bool sameRegion(const ControlRegion &LHS, const ControlRegion &RHS) {
    return LHS.Controller == RHS.Controller && LHS.Part == RHS.Part &&
           LHS.Function == RHS.Function && LHS.Depth == RHS.Depth;
  }

  void emitControlRegions(llvm::ArrayRef<RenderedPoint> Points, uint64_t End) {
    llvm::SmallVector<RecordedControlRegion, 8> Open;
    llvm::SmallVector<RecordedControlRegion, 16> Regions;
    for (const RenderedPoint &Rendered : Points) {
      llvm::SmallVector<ControlRegion, 8> Desired =
          controlPath(Rendered.Recorded->Point);
      llvm::SmallVector<ControlRegion, 8> Inherited;
      for (const RecordedControlRegion &Region : Open)
        if (Region.Region.Depth < Rendered.Recorded->Point.Depth)
          Inherited.push_back(Region.Region);
      llvm::append_range(Inherited, Desired);
      Desired = std::move(Inherited);
      size_t Common = 0;
      while (Common != Open.size() && Common != Desired.size() &&
             sameRegion(Open[Common].Region, Desired[Common]))
        ++Common;
      while (Open.size() != Common) {
        Open.back().End = Rendered.Begin;
        Regions.push_back(Open.pop_back_val());
      }
      for (; Common != Desired.size(); ++Common)
        Open.push_back({Desired[Common], Rendered.Begin, Rendered.Begin});
    }
    while (!Open.empty()) {
      Open.back().End = End;
      Regions.push_back(Open.pop_back_val());
    }

    for (const RecordedControlRegion &Recorded : Regions) {
      const ControlRegion &Region = Recorded.Region;
      llvm::json::Object Args;
      Args["depth"] = static_cast<int64_t>(Region.Depth);
      Args["source"] = sourceKind(interp::DebugSource(Region.Controller));
      if (!Region.Branch.empty())
        Args["branch"] = Region.Branch.str();
      addRange(Args, Region.Range, Context.getSourceManager());
      Output.emitComplete(Region.Name, "constexpr.control", Recorded.Begin,
                          Recorded.End, std::move(Args));
    }
  }

  void emitPoints(llvm::ArrayRef<RenderedPoint> Points) {
    for (const RenderedPoint &Point : Points)
      emitPoint(*Point.Recorded, Point.Begin, Point.End);
  }

  llvm::SmallVector<RenderedPoint, 16>
  renderPoints(const RecordedEvaluation &Evaluation,
               llvm::ArrayRef<bool> Suppressed, uint64_t Begin, uint64_t &End) {
    llvm::SmallVector<RenderedPoint, 16> Result;
    uint64_t Cursor = Begin;
    for (size_t I = 0; I != Evaluation.Points.size(); ++I) {
      uint64_t RawEnd = I + 1 == Evaluation.Points.size()
                            ? Evaluation.End.Instruction
                            : Evaluation.Points[I + 1].Point.Instruction;
      uint64_t Duration = std::max<uint64_t>(
          1, RawEnd - Evaluation.Points[I].Point.Instruction);
      if (!Suppressed.empty() && Suppressed[I])
        continue;
      Result.push_back({&Evaluation.Points[I], Cursor, Cursor + Duration});
      Cursor += Duration;
    }
    End = Cursor;
    return Result;
  }

  void emitInstantiations(const RecordedEvaluation &Evaluation,
                          llvm::ArrayRef<RenderedPoint> Points,
                          uint64_t Begin) {
    if (Evaluation.Instantiations.empty())
      return;

    size_t FirstAnchor = Evaluation.Instantiations.front().PointAnchor;
    llvm::SmallVector<TemplateInstantiation, 4> Events;
    for (const RecordedInstantiation &Instantiation :
         Evaluation.Instantiations) {
      FirstAnchor = std::min(FirstAnchor, Instantiation.PointAnchor);
      Events.push_back(Instantiation.Event);
    }
    uint64_t Instruction = Begin;
    for (const RenderedPoint &Rendered : Points) {
      size_t Index =
          static_cast<size_t>(Rendered.Recorded - Evaluation.Points.data());
      if (Index >= FirstAnchor)
        break;
      Instruction = Rendered.Begin;
    }
    // Build one forest for all callbacks in this evaluation.  Emitting each
    // callback separately duplicates its captured ancestors and flattens the
    // relationship between instantiations required by other instantiations.
    for (const TemplateNode &Root : buildInstantiationForest(Events))
      Instruction = emitTemplateNode(Root, Instruction, 0, Evaluation.Begin.ID);
  }

  void emitNestedEvaluations(const RecordedEvaluation &Parent,
                             uint64_t ParentBegin, uint64_t ParentEnd) {
    for (const RecordedEvaluation &Input : Parent.Children) {
      if (Input.IsFold) {
        if (Input.End.Status != interp::DebugEvaluationStatus::Completed ||
            llvm::any_of(Folds, [&](const RecordedEvaluation &Fold) {
              return sameFold(Fold, Input);
            }))
          continue;
        Folds.push_back(Input);
      }

      RecordedEvaluation Evaluation = Input;
      attachResult(Evaluation);
      applyEvaluationContext(Evaluation, !Evaluation.IsFold);
      uint64_t RawOffset =
          Evaluation.Begin.Instruction >= Parent.Begin.Instruction
              ? Evaluation.Begin.Instruction - Parent.Begin.Instruction
              : 0;
      uint64_t Begin = ParentEnd > ParentBegin
                           ? std::min(ParentEnd - 1, ParentBegin + RawOffset)
                           : ParentBegin;
      uint64_t End = Begin;
      llvm::SmallVector<RenderedPoint, 16> Points =
          renderPoints(Evaluation, {}, Begin, End);
      if (Points.empty())
        End = Begin + std::max<uint64_t>(1, Evaluation.End.Instruction -
                                                Evaluation.Begin.Instruction);
      End = std::min(ParentEnd, std::max(Begin + 1, End));
      emitInstantiationContext(Evaluation, Begin, End);
      emitEvaluation(Evaluation, Evaluation.IsFold, Begin, End);
      emitFrames(Points, End);
      emitExpressionRegions(Points, End);
      emitControlRegions(Points, End);
      emitPoints(Points);
      emitInstantiations(Evaluation, Points, Begin);
      emitNestedEvaluations(Evaluation, Begin, End);
    }
  }

  void printFold(const RecordedEvaluation &Input) {
    RecordedEvaluation Fold = Input;
    attachResult(Fold);
    applyEvaluationContext(Fold, false);
    bool IsTemplateInstantiation =
        Fold.Begin.Kind == interp::DebugEvaluationKind::TemplateInstantiation;
    uint64_t Begin = Output.currentInstruction();
    uint64_t End = Begin;
    llvm::SmallVector<RenderedPoint, 16> Points =
        renderPoints(Fold, {}, Begin, End);
    if (Points.empty())
      End = Begin + std::max<uint64_t>(1, Fold.End.Instruction -
                                              Fold.Begin.Instruction);
    emitInstantiationContext(Fold, Begin, End);
    emitEvaluation(Fold, !IsTemplateInstantiation, Begin, End);
    emitFrames(Points, End);
    emitExpressionRegions(Points, End);
    emitControlRegions(Points, End);
    emitPoints(Points);
    emitInstantiations(Fold, Points, Begin);
    emitNestedEvaluations(Fold, Begin, End);
    Output.flush();
  }

  void printRequired(RecordedEvaluation Evaluation) {
    attachResult(Evaluation);
    applyEvaluationContext(Evaluation, true);
    interp::DebugSource Source = Evaluation.Begin.Source;
    if (const auto *D = dyn_cast_if_present<StaticAssertDecl>(Source.asDecl()))
      Evaluation.RequirementSatisfied = !D->isFailed();
    llvm::SmallVector<bool, 16> Suppressed(Evaluation.Points.size(), false);
    for (size_t I = 0; I != Evaluation.Points.size();) {
      const RecordedEvaluation *Best = nullptr;
      for (const RecordedEvaluation &Fold : Folds)
        if (matches(Fold, Evaluation.Points, I) &&
            (!Best || Fold.Points.size() > Best->Points.size()))
          Best = &Fold;
      if (!Best) {
        ++I;
        continue;
      }
      size_t Next = I + Best->Points.size();
      std::fill(Suppressed.begin() + I, Suppressed.begin() + Next, true);
      I += Best->Points.size();
    }

    uint64_t Begin = Output.currentInstruction();
    uint64_t End = Begin;
    llvm::SmallVector<RenderedPoint, 16> Points =
        renderPoints(Evaluation, Suppressed, Begin, End);
    // A recalled fold is represented by its original fold slice and its
    // children. Do not manufacture another full-cost slice for the recall.
    if (Points.empty() && !Evaluation.Points.empty())
      return;
    if (Points.empty())
      End = Begin + std::max<uint64_t>(1, Evaluation.End.Instruction -
                                              Evaluation.Begin.Instruction);
    emitInstantiationContext(Evaluation, Begin, End);
    emitEvaluation(Evaluation, false, Begin, End);
    emitFrames(Points, End);
    emitExpressionRegions(Points, End);
    emitControlRegions(Points, End);
    emitPoints(Points);
    emitInstantiations(Evaluation, Points, Begin);
    emitNestedEvaluations(Evaluation, Begin, End);
    Output.flush();
  }

  void flushPendingEvaluation() {
    if (!PendingEvaluation)
      return;
    printRequired(std::move(*PendingEvaluation));
    PendingEvaluation.reset();
  }

  void flushPendingInstantiations() {
    if (PendingInstantiations.empty())
      return;
    emitTemplateInstantiations(PendingInstantiations);
    PendingInstantiations.clear();
    Output.flush();
  }

  void flushPending() {
    flushPendingEvaluation();
    flushPendingInstantiations();
  }

  TraceWriter &Output;
  ASTContext &Context;
  TemplateInstantiationTracker Instantiations;
  unsigned NextInstantiationID = 0;
  llvm::DenseMap<unsigned, RecordedEvaluation> ActiveEvaluations;
  llvm::SmallVector<unsigned, 4> EvaluationStack;
  std::optional<RecordedEvaluation> PendingEvaluation;
  llvm::SmallVector<RecordedEvaluation, 4> Folds;
  llvm::SmallVector<TemplateInstantiation, 16> PendingInstantiations;
  std::set<std::pair<const Decl *, unsigned>> ContextInstantiations;
};

TraceRecorder::TraceRecorder(TraceWriter &Output, CompilerInstance &Compiler)
    : State(std::make_unique<Impl>(Output, Compiler)) {
  installDebugInterpreter(Debugger);
  Debugger.countInstructions(Output.currentInstruction());
  Debugger.OnPoint = Impl::trace;
  Debugger.PointContext = State.get();
  Debugger.OnPointResult = Impl::pointResult;
  Debugger.PointResultContext = State.get();
  Debugger.OnEvaluation = Impl::evaluation;
  Debugger.EvaluationContext = State.get();
  Debugger.EvaluationLocation = [](void *Opaque) {
    return defaultArgumentUseLocation(*static_cast<CompilerInstance *>(Opaque));
  };
  Debugger.EvaluationLocationContext = &Compiler;
}

TraceRecorder::~TraceRecorder() { finish(); }

void TraceRecorder::finish() {
  if (State)
    State->flushPending();
}

ASTMutationListener *TraceRecorder::mutationListener() {
  return State->Instantiations.listener();
}

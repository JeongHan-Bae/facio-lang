#pragma once

#include "../../../domain/tokens/token.hpp"
#include "../machine_contract.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace facio::compiler::backends::subleq_target::op_ir {

template <typename Tag>
struct Id {
    std::uint32_t value;
    using tag_type [[maybe_unused]] = Tag;
    constexpr Id() = default;

    [[maybe_unused]] constexpr Id(std::uint32_t raw) noexcept : value(raw) {}
    constexpr operator std::size_t() const noexcept { return value; }
};
struct ValueTag {};
struct PlaceTag {};
struct BlockTag {};
struct TypeTag {};
struct SiteTag {};
using ValueId = Id<ValueTag>;
using PlaceId = Id<PlaceTag>;
using BlockId = Id<BlockTag>;
using TypeId = Id<TypeTag>;
using SourceSiteId = Id<SiteTag>;
static_assert(jh::pod::pod_like<ValueId> && jh::pod::pod_like<PlaceId> &&
              jh::pod::pod_like<BlockId> && jh::pod::pod_like<TypeId> &&
              jh::pod::pod_like<SourceSiteId>);
using SymbolId = std::uint32_t;
using ProcedureId = std::uint32_t;

enum class TypeKind : std::uint8_t { int32, boolean, record, array };
struct Field { std::string name; TypeId type; };
struct Type { TypeKind kind; TypeId element; std::uint32_t length; std::vector<Field> fields; };
enum class SymbolKind : std::uint8_t { constant, global, input, output, local, parameter };
struct Symbol {
    std::string name;
    TypeId type;
    SymbolKind kind;
    std::optional<std::vector<std::int32_t>> static_cells;
};
enum class UnaryOp : std::uint8_t { negate, logical_not };
enum class BinaryOp : std::uint8_t {
    add, subtract, multiply, divide, modulo, less, less_equal, greater,
    greater_equal, equal, not_equal,
};

struct Scalar { ValueId out; TypeId type; std::int32_t value; };
struct Read { ValueId out; PlaceId place; };
struct Unary { ValueId out; UnaryOp op; ValueId operand; };
struct Binary { ValueId out; BinaryOp op; ValueId left; ValueId right;
                bool divisor_nonzero; };
struct ConstructRecord { ValueId out; TypeId type; std::vector<std::pair<std::string, ValueId>> fields; };
struct ConstructArrayList { ValueId out; TypeId type; std::vector<ValueId> elements; };
struct ConstructArrayRepeat { ValueId out; TypeId type; ValueId element; std::uint32_t count; };
struct ExtractField { ValueId out; ValueId base; std::string field; };
struct CheckedIndexValue { ValueId out; ValueId base; ValueId index; };
struct NormalizeBool { ValueId out; ValueId source; };
struct CopyValue { ValueId out; ValueId source; };
struct LocateRoot { PlaceId out; SymbolId root; };
struct LocateField { PlaceId out; PlaceId base; std::string field; };
struct LocateIndex { PlaceId out; PlaceId base; ValueId index; };
struct CheckDisjoint { std::vector<PlaceId> targets; bool check_only = false; };
struct PrepareValue { ValueId out; ValueId source; };
struct Commit { PlaceId target; ValueId prepared; };
struct InitSymbol { SymbolId symbol; std::optional<ValueId> value; };
struct BranchFalse { ValueId condition; std::uint32_t target; };
struct BranchTrue { ValueId condition; std::uint32_t target; };
struct Jump { std::uint32_t target; };
struct SnapshotArgument { ValueId value; };
struct BorrowArgument { PlaceId source; };
using CallArgument = std::variant<SnapshotArgument, BorrowArgument>;
struct Call { ProcedureId procedure; std::vector<CallArgument> bindings; };
struct Return {};
struct Halt {};
struct Trap {};
struct Present {};
struct Yield {};
struct WaitInput {};
using Node = std::variant<Scalar, Read, Unary, Binary, ConstructRecord,
                          ConstructArrayList, ConstructArrayRepeat, ExtractField,
                          CheckedIndexValue, NormalizeBool, CopyValue, LocateRoot,
                          LocateField, LocateIndex, CheckDisjoint, PrepareValue,
                          Commit, InitSymbol, BranchFalse, BranchTrue, Jump, Call,
                          Return, Halt, Trap, Present, Yield, WaitInput>;

struct Effect {
    bool reads_state = false;
    bool writes_state = false;
    bool may_trap = false;
    bool may_suspend = false;
    bool publishes = false;
    bool may_latch_input = false;
    bool terminates = false;
    bool may_not_terminate = false;
};
struct Operation { Node node; Effect effect; SourceSiteId site; };
struct SourceProcedure {
    std::optional<ProcedureId> source_id;
    std::string source_name;
};
struct Program {
    std::vector<Type> types;
    std::vector<Symbol> symbols;
    std::vector<domain::SourceSpan> source_sites;
    std::vector<Operation> operations;
    std::vector<TypeId> value_types;
    std::vector<TypeId> place_types;
    std::vector<std::uint32_t> procedure_entry;
    std::vector<std::vector<SymbolId>> procedure_parameters;
    std::vector<SourceProcedure> source_procedures;
    std::uint32_t entry = 0;
    std::uint32_t value_count = 0;
    std::uint32_t place_count = 0;
};

} // namespace facio::compiler::backends::subleq_target::op_ir

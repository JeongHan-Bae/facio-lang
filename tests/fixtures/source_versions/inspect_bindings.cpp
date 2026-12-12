// Test and verification fixture: dump final public Mid IR call bindings and
// preparation writes. Link only facio::language, without a target backend.
// A successful exit means the dump was produced, not that it was accepted.
#include <facio/compiler/compiler.hpp>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <variant>

namespace fc = facio::compiler;
namespace t = fc::domain::typed_ir;
namespace m = fc::domain::mid_ir;

static bool inspect(const char* path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) { std::cerr << "Cannot open " << path << '\n'; return false; }
    std::string source(std::istreambuf_iterator<char>{f}, {});
    auto ir = fc::compile(source);
    std::cout << "\nsource " << path << '\n';
    if (!ir) { std::cerr << fc::compile_error_name(ir.error().code) << '\n'; return false; }
    const auto& g = ir->typed;
    auto symbol = [&](t::SymbolId id) {
        const auto& s = g.symbols.at(id);
        std::cout << s.name << '#' << id;
        if (s.generated_preparation) std::cout << "(prep)";
    };
    auto span = [](auto s) { std::cout << '[' << s.begin << ',' << s.end << ')'; };
    auto place = [&](const auto& p) {
        symbol(p.root);
        for (const auto& st : p.steps) {
            if (const auto* a = std::get_if<t::FieldStep>(&st)) std::cout << '.' << a->name;
            else {
                const auto id = std::get<t::IndexStep>(st).index;
                const auto& e = g.values.at(id);
                std::cout << "[expr#" << id;
                if (const auto* r = std::get_if<t::Read>(&e.node)) {
                    std::cout << ' '; symbol(r->symbol);
                } else if (e.constant_state == t::ConstState::known) std::cout << '=' << e.known_value;
                std::cout << ']';
            }
        }
    };
    auto value = [&](t::ExprId id) {
        const auto& v = g.values.at(id);
        std::cout << "expr#" << id << ' ';
        if (const auto* r = std::get_if<t::Read>(&v.node)) symbol(r->symbol);
        else if (const auto* p = std::get_if<t::ProjectedRead>(&v.node)) place(*p);
        else if (v.constant_state == t::ConstState::known) std::cout << "known=" << v.known_value;
        std::cout << " origin="; span(v.source);
    };
    unsigned pc = 0;
    for (const auto& op : ir->code) {
        std::cout << pc++ << ' '; span(op.origin);
        if (op.op == m::Op::call) {
            const auto& call = std::get<t::Call>(g.statements.at(op.operand).node);
            std::cout << " call " << g.procedures.at(call.procedure).name;
            std::size_t i = 0;
            for (const auto& binding : call.bindings) {
                std::cout << "\n    binding#" << i++;
                if (const auto* b = std::get_if<t::BorrowArgument>(&binding)) {
                    std::cout << " borrow "; place(g.places.at(b->source));
                    std::cout << " capture="; span(b->capture);
                } else {
                    std::cout << " snapshot "; value(std::get<t::SnapshotArgument>(binding).value);
                }
            }
        } else if (op.op == m::Op::execute_assignment) {
            const auto* a = std::get_if<t::Assign>(&g.statements.at(op.operand).node);
            if (!a) std::cout << " compound assignment";
            else {
                const auto& p = g.places.at(a->target);
                const auto k = g.types.at(p.type).kind;
                std::cout << ((k == t::TypeKind::record || k == t::TypeKind::array)
                              ? " aggregate write " : " scalar write ");
                place(p); std::cout << " <- "; value(a->value);
            }
        } else if (op.op == m::Op::check_places) std::cout << " check_places";
        else if (op.op == m::Op::yield) std::cout << " yield";
        else if (op.op == m::Op::present) std::cout << " present";
        else std::cout << " op#" << static_cast<unsigned>(op.op);
        std::cout << '\n';
    }
    return true;
}

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    bool good = true;
    for (int n=1; n<argc; ++n) good = inspect(argv[n]) && good;
    return good ? 0 : 1;
}

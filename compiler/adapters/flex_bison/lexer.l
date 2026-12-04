%option noyywrap nounput noinput prefix="facio_flex"
%{
#include "scanner_codes.hpp"
#include <cstddef>
#include <new>
#include <stdexcept>
#include <string_view>
namespace facio::compiler::adapters {
extern std::size_t scanner_offset;
extern std::size_t token_begin;
}
[[noreturn]] static void scanner_fatal(const char* message) {
    if (std::string_view(message).starts_with("out of dynamic memory")) throw std::bad_alloc{};
    throw std::runtime_error(message);
}
#define YY_FATAL_ERROR(message) scanner_fatal(message)
#define YY_USER_ACTION facio::compiler::adapters::token_begin = facio::compiler::adapters::scanner_offset; facio::compiler::adapters::scanner_offset += yyleng;
#define FACIO_TOKEN(kind) facio::compiler::adapters::scanner_code(facio::compiler::domain::TokenKind::kind)
%}
%%
"int"           return FACIO_TOKEN(int_kw);
"bool"          return FACIO_TOKEN(bool_kw);
"const"         return FACIO_TOKEN(const_kw);
"consteval"     return FACIO_TOKEN(consteval_kw);
"function"      return FACIO_TOKEN(function_kw);
"input"         return FACIO_TOKEN(input_kw);
"output"        return FACIO_TOKEN(output_kw);
"struct"        return FACIO_TOKEN(struct_kw);
"procedure"     return FACIO_TOKEN(procedure_kw);
"if"            return FACIO_TOKEN(if_kw);
"else"          return FACIO_TOKEN(else_kw);
"while"         return FACIO_TOKEN(while_kw);
"return"        return FACIO_TOKEN(return_kw);
"break"         return FACIO_TOKEN(break_kw);
"continue"      return FACIO_TOKEN(continue_kw);
"unpack"        return FACIO_TOKEN(unpack_kw);
"true"          return FACIO_TOKEN(true_kw);
"false"         return FACIO_TOKEN(false_kw);
"present"       return FACIO_TOKEN(present_kw);
"yield"         return FACIO_TOKEN(yield_kw);
"halt"          return FACIO_TOKEN(halt_kw);
"wait_input"    return FACIO_TOKEN(wait_input_kw);
"trap"          return FACIO_TOKEN(trap_kw);
"//"[^\n]*      ;
[ \t\r\n]+      ;
"<="            return FACIO_TOKEN(less_equal);
">="            return FACIO_TOKEN(greater_equal);
"=="            return FACIO_TOKEN(equal);
"!="            return FACIO_TOKEN(not_equal);
"&&"            return FACIO_TOKEN(logical_and);
"||"            return FACIO_TOKEN(logical_or);
"+="            return FACIO_TOKEN(plus_assign);
"-="            return FACIO_TOKEN(minus_assign);
"("             return FACIO_TOKEN(left_paren);
")"             return FACIO_TOKEN(right_paren);
"{"             return FACIO_TOKEN(left_brace);
"}"             return FACIO_TOKEN(right_brace);
"["             return FACIO_TOKEN(left_bracket);
"]"             return FACIO_TOKEN(right_bracket);
","             return FACIO_TOKEN(comma);
";"             return FACIO_TOKEN(semicolon);
":"             return FACIO_TOKEN(colon);
"."             return FACIO_TOKEN(dot);
"="             return FACIO_TOKEN(assign);
"+"             return FACIO_TOKEN(plus);
"-"             return FACIO_TOKEN(minus);
"*"             return FACIO_TOKEN(star);
"/"             return FACIO_TOKEN(slash);
"%"             return FACIO_TOKEN(percent);
"!"             return FACIO_TOKEN(logical_not);
"<"             return FACIO_TOKEN(less);
">"             return FACIO_TOKEN(greater);
0|[1-9][0-9]*   return FACIO_TOKEN(decimal);
[A-Za-z_][A-Za-z0-9_]* return FACIO_TOKEN(identifier);
.               return FACIO_TOKEN(invalid);
%%

namespace facio::compiler::adapters::generated {

YY_BUFFER_STATE scan_bytes(const char* bytes, std::size_t length) {
    return facio_flex_scan_bytes(bytes, static_cast<int>(length));
}

void delete_buffer(YY_BUFFER_STATE buffer) {
    facio_flex_delete_buffer(buffer);
}

int lex() {
    return facio_flexlex();
}

} // namespace facio::compiler::adapters::generated

#include "lex.h"

const char *lex_name(TokenKind kind) {
    static const char *const names[TK_COUNT] = {
        [TK_EOF] = "end of input", [TK_ERROR] = "invalid token",
        [TK_NL] = "newline", [TK_SEMI] = ";", [TK_COMMA] = ",",
        [TK_IDENT] = "identifier", [TK_CONST] = "constant",
        [TK_IVAR] = "instance variable", [TK_CVAR] = "class variable",
        [TK_GVAR] = "global variable", [TK_INT] = "integer",
        [TK_FLOAT] = "float", [TK_STRING] = "string", [TK_SYMBOL] = "symbol",
        [TK_REGEX] = "regular expression", [TK_WORDS] = "word list",
        [TK_LPAREN] = "(", [TK_RPAREN] = ")", [TK_LBRACKET] = "[",
        [TK_RBRACKET] = "]", [TK_LBRACE] = "{", [TK_RBRACE] = "}",
        [TK_DOT] = ".", [TK_DOT2] = "..", [TK_DOT3] = "...",
        [TK_SAFE_NAV] = "&.", [TK_COLON] = ":", [TK_COLON2] = "::",
        [TK_QUESTION] = "?", [TK_ASSIGN] = "=", [TK_OP_ASSIGN] = "compound assignment",
        [TK_ARROW] = "->", [TK_ASSOC] = "=>", [TK_PLUS] = "+", [TK_MINUS] = "-",
        [TK_STAR] = "*", [TK_SLASH] = "/", [TK_PERCENT] = "%", [TK_POW] = "**",
        [TK_SHL] = "<<", [TK_SHR] = ">>", [TK_AMP] = "&", [TK_PIPE] = "|",
        [TK_CARET] = "^", [TK_TILDE] = "~", [TK_BANG] = "!",
        [TK_AND_AND] = "&&", [TK_OR_OR] = "||", [TK_EQ] = "==", [TK_EQ3] = "===",
        [TK_NE] = "!=", [TK_LT] = "<", [TK_GT] = ">", [TK_LE] = "<=", [TK_GE] = ">=",
        [TK_CMP] = "<=>", [TK_MATCH] = "=~", [TK_NMATCH] = "!~",
        [TK_IF] = "if", [TK_ELSIF] = "elsif", [TK_ELSE] = "else",
        [TK_UNLESS] = "unless", [TK_THEN] = "then", [TK_END] = "end",
        [TK_WHILE] = "while", [TK_UNTIL] = "until", [TK_FOR] = "for", [TK_IN] = "in",
        [TK_DO] = "do", [TK_BREAK] = "break", [TK_NEXT] = "next", [TK_REDO] = "redo",
        [TK_RETURN] = "return", [TK_YIELD] = "yield", [TK_DEF] = "def",
        [TK_CLASS] = "class", [TK_MODULE] = "module", [TK_SELF] = "self",
        [TK_SUPER] = "super", [TK_NIL] = "nil", [TK_TRUE] = "true", [TK_FALSE] = "false",
        [TK_BEGIN] = "begin", [TK_RESCUE] = "rescue", [TK_ENSURE] = "ensure",
        [TK_RETRY] = "retry", [TK_CASE] = "case", [TK_WHEN] = "when",
        [TK_AND] = "and", [TK_OR] = "or", [TK_NOT] = "not", [TK_ALIAS] = "alias",
        [TK_UNDEF] = "undef", [TK_DEFINED] = "defined?", [TK_FILE] = "__FILE__",
        [TK_LINE] = "__LINE__", [TK_ENCODING] = "__ENCODING__",
        [TK_PREEXE] = "BEGIN", [TK_POSTEXE] = "END"
    };
    if ((unsigned)kind >= TK_COUNT || !names[kind]) return "unknown token";
    return names[kind];
}

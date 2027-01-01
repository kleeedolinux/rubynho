#ifndef RN_PARSER_H
#define RN_PARSER_H
#include "../internal.h"
#include "../lex/lex.h"

typedef enum {
    PREC_NONE, PREC_OR_WORD, PREC_NOT, PREC_ASSIGN, PREC_TERNARY, PREC_RANGE,
    PREC_OR, PREC_AND, PREC_EQ, PREC_CMP, PREC_BIT_OR, PREC_BIT_AND,
    PREC_SHIFT, PREC_SUM, PREC_PRODUCT, PREC_NEG, PREC_POW, PREC_UNARY, PREC_CALL
} Prec;

typedef enum { S_TOP, S_METHOD, S_CLASS, S_BLOCK, S_LAMBDA } ScopeKind;
typedef struct Loop {
    uint32_t condition, body, breaks;
    uint16_t mark;
    struct Loop *parent;
} Loop;
/* Local lookups need only the spelling. Keep keyword metadata here so
 * bare super can reload current parameter values without runtime tables. */
typedef struct {
    const char *start;
    size_t len;
    enum { LOCAL_NORMAL, LOCAL_KEYWORD, LOCAL_KWREST } kind;
} Local;

static inline Local rn_p_local(Token name) {
    return (Local){name.start, name.len, LOCAL_NORMAL};
}

static inline Token rn_p_local_name(Local local) {
    return (Token){.kind = TK_IDENT, .start = local.start, .len = local.len};
}

typedef struct Scope {
    struct Scope *parent;
    Function *fn;
    ScopeKind kind;
    Local *locals;
    size_t capacity;
    Loop *loop;
    bool auto_params, inner_numbered;
    bool in_rescue;
    uint32_t retry_pc;
    unsigned suppress_do;
} Scope;
typedef struct {
    rn_State *L;
    Lexer lex;
    Token cur, prev;
    Scope *scope;
    const char *filename;
    bool failed;
    unsigned depth;
} Parser;

/* Errors are sticky. On failure cur becomes TK_EOF. */
void rn_p_syntax(Parser *p, const char *message);
void rn_p_advance(Parser *p);
Token rn_p_peek(Parser *p);
bool rn_p_match(Parser *p, TokenKind kind);
void rn_p_expect(Parser *p, TokenKind kind);
void rn_p_skip_nl(Parser *p);
bool rn_p_separators(Parser *p);
bool rn_p_enter(Parser *p);
void rn_p_leave(Parser *p);
Token rn_p_spelling(const char *name);
bool rn_p_named(Token t, const char *name);

uint32_t rn_p_pc(Parser *p);
uint32_t rn_p_emit(Parser *p, Op op, uint32_t a, uint16_t b);
uint32_t rn_p_jump(Parser *p, Op op);
void rn_p_patch(Parser *p, uint32_t at);
void rn_p_insert_op(Parser *p, uint32_t start, Op op);
void rn_p_patch_to(Parser *p, uint32_t at, uint32_t target);
uint32_t rn_p_constant(Parser *p, Value value);
uint32_t rn_p_name_const(Parser *p, Token name);
void rn_p_send_name(Parser *p, const char *name, uint16_t argc);

/* Begin assigns p->scope to child iff successful. Always end a successful
 * child, even after syntax errors. end_scope adds implicit return, restores
 * parent and returns parent pool index of the function. */
bool rn_p_begin_scope(Parser *p, Scope *child, ScopeKind kind, Token name);
uint32_t rn_p_end_scope(Parser *p);
uint32_t rn_p_declare_local(Parser *p, Token name);
void rn_p_assign_name(Parser *p, Token name);
bool rn_p_assign_local(Parser *p, Token name, uint32_t *slot, uint16_t *depth);
bool rn_p_lookup_local(Parser *p, Token name, uint32_t *slot, uint16_t *depth);
bool rn_p_resolve_local(Parser *p, Token name, uint32_t *slot, uint16_t *depth);

/* expr consumes operators with precedence >= min_prec.
 * body leaves one value on stack. Terminators unconsumed. */
void rn_p_expr(Parser *p, int min_prec);
void rn_p_body(Parser *p);
void rn_p_interpolation(Parser *p, Token source);
bool rn_p_terminator(TokenKind kind);

/* Prefix and infix parsers receive an already consumed token. */
int rn_p_precedence(TokenKind kind);
Op rn_p_binary_op(TokenKind kind);
void rn_p_infix(Parser *p, Token op);
void rn_p_unary(Parser *p, Token op);
Array *rn_p_pattern(Parser *p, bool strict);
void rn_p_require_keys(Parser *p, const Array *checks);
void rn_p_resolve_jumps(Parser *p, uint32_t head, uint16_t break_mark);
void rn_p_match_pattern(Parser *p, bool required);
void rn_p_control(Parser *p, Token keyword);
bool rn_p_method_name(TokenKind kind);
void rn_p_method_def(Parser *p);
void rn_p_class_def(Parser *p, Token keyword);
void rn_p_literal(Parser *p, Token value);
void rn_p_collection(Parser *p, Token open);
bool rn_p_starts_label(Parser *p);
bool rn_p_label_constant(Parser *p, Token key, uint32_t *index);
void rn_p_keyword_hash(Parser *p);
bool rn_p_parameter_item(Parser *p, TokenKind close, bool *keywords, bool *rest_keywords);
void rn_p_finish_keywords(Parser *p, bool keywords, bool rest_keywords);
bool rn_p_bind_parameter(Parser *p, bool local, TokenKind close);
void rn_p_block(Parser *p, Token open, ScopeKind kind);
void rn_p_lambda_expr(Parser *p);
void rn_p_begin_expr(Parser *p);
void rn_p_rescue_modifier(Parser *p, uint32_t start);
void rn_p_defined(Parser *p);
void rn_p_variable(Parser *p, Token name, int min_prec);
void rn_p_member_write(Parser *p, Token name, unsigned argc, bool packed);
void rn_p_parse_call(Parser *p, Token name, bool is_bare);
void rn_p_postfix(Parser *p, Token op);
void rn_p_parse_yield_super(Parser *p, Token keyword);

#endif

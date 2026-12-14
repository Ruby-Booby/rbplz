#include "rbplz_core.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef enum TokenKind {
    TK_END, TK_NEWLINE, TK_IDENTIFIER, TK_INTEGER, TK_FLOAT, TK_STRING,
    TK_TRUE, TK_FALSE, TK_NONE, TK_WHEN, TK_RETURN, TK_FOR, TK_IN, TK_ELSE,
    TK_BREAK, TK_CONTINUE, TK_GLOBAL, TK_IMPORT, TK_LPAREN, TK_RPAREN,
    TK_LBRACKET, TK_RBRACKET, TK_COMMA, TK_BLOCK_OPEN, TK_BLOCK_CLOSE,
    TK_ASSIGN, TK_PLUS, TK_MINUS, TK_SLASH, TK_STAR, TK_CONCAT, TK_SPLIT,
    TK_INCREMENT, TK_DECREMENT, TK_LESS, TK_GREATER, TK_LESS_EQUAL,
    TK_GREATER_EQUAL, TK_EQUAL, TK_NOT_EQUAL, TK_AND, TK_OR, TK_NOT, TK_RANGE
} TokenKind;

typedef struct Location { int file_id, line, column; const char *path; } Location;
typedef struct Token { TokenKind kind; char *text; double number; Location at; } Token;
typedef struct TokenList { Token *items; size_t count, capacity; } TokenList;
typedef struct Arena { void **items; size_t count, capacity; } Arena;

typedef enum ExprKind { EX_LITERAL, EX_NAME, EX_UNARY, EX_BINARY, EX_ARRAY, EX_INDEX, EX_CALL } ExprKind;
typedef enum LiteralKind { LIT_NONE, LIT_INTEGER, LIT_FLOAT, LIT_STRING, LIT_BOOLEAN } LiteralKind;
typedef struct Expr Expr;
typedef struct ExprList { Expr **items; size_t count, capacity; } ExprList;

struct Expr {
    ExprKind kind;
    Location at;
    uint32_t depth;
    union {
        struct { LiteralKind kind; char *text; double number; bool boolean; } literal;
        char *name;
        struct { TokenKind op; Expr *operand; } unary;
        struct { Expr *left; TokenKind op; Expr *right; } binary;
        ExprList list;
        struct { Expr *target; Expr *index; } index;
        struct { Expr *target; ExprList arguments; } call;
    } as;
};

typedef enum StmtKind {
    ST_IMPORT, ST_FUNCTION, ST_GLOBAL, ST_ASSIGN, ST_SPLIT, ST_INCREMENT,
    ST_EXPRESSION, ST_IF, ST_WHILE, ST_FOR, ST_RETURN, ST_BREAK, ST_CONTINUE
} StmtKind;
typedef struct Stmt Stmt;
typedef struct StmtList { Stmt **items; size_t count, capacity; } StmtList;
typedef struct NameList { char **items; size_t count, capacity; } NameList;

struct Stmt {
    StmtKind kind;
    Location at;
    union {
        char *name;
        struct { char *path; } import;
        struct { char *name; NameList parameters; StmtList body; } function;
        struct { Expr *target; Expr *value; } assign;
        struct { char *left; Expr *position; char *right; } split;
        struct { Expr *target; int amount; } increment;
        Expr *expression;
        struct { Expr *condition; StmtList then_body; StmtList else_body; bool has_else; } branch;
        struct { Expr *condition; StmtList body; } while_loop;
        struct { char *variable; Expr *iterable; StmtList body; } for_loop;
        struct { Expr *value; } return_value;
    } as;
};

typedef struct SourceUnit { char *path; int file_id; StmtList statements; } SourceUnit;
typedef struct UnitList { SourceUnit **items; size_t count, capacity; } UnitList;

typedef struct CompileContext {
    Arena arena;
    UnitList units;
    RbCompilation *output;
    RbCompileOptions options;
    char *import_root;
    size_t total_source_bytes;
} CompileContext;

static bool valid_utf8_source(const uint8_t *text, size_t length) {
    for (size_t i = 0; i < length;) {
        uint8_t first = text[i++];
        if (!first) return false;
        if (first < 0x80) continue;
        unsigned continuation;
        uint32_t value;
        if (first >= 0xc2 && first <= 0xdf) { continuation = 1; value = first & 0x1fU; }
        else if (first >= 0xe0 && first <= 0xef) { continuation = 2; value = first & 0x0fU; }
        else if (first >= 0xf0 && first <= 0xf4) { continuation = 3; value = first & 0x07U; }
        else return false;
        if (continuation > length - i) return false;
        for (unsigned j = 0; j < continuation; j++) {
            uint8_t next = text[i++];
            if ((next & 0xc0U) != 0x80U) return false;
            value = (value << 6) | (next & 0x3fU);
        }
        if ((continuation == 2 && value < 0x800U) || (continuation == 3 && value < 0x10000U)
            || (value >= 0xd800U && value <= 0xdfffU) || value > 0x10ffffU) return false;
    }
    return true;
}

static void *arena_alloc(Arena *arena, size_t size) {
    void *item = rb_allocate(size);
    if (arena->count == arena->capacity) {
        arena->capacity = rb_grow_capacity(arena->capacity, rb_checked_add_size(arena->count, 1), 64);
        arena->items = rb_reallocate_array(arena->items, arena->capacity, sizeof(void *));
    }
    arena->items[arena->count++] = item;
    return item;
}

static char *arena_bytes(Arena *arena, const char *text, size_t length) {
    char *result = arena_alloc(arena, rb_checked_add_size(length, 1));
    memcpy(result, text, length);
    result[length] = 0;
    return result;
}

static char *arena_string(Arena *arena, const char *text) { return arena_bytes(arena, text, strlen(text)); }

static void push_token(TokenList *list, Token item) {
    if (list->count == list->capacity) {
        list->capacity = rb_grow_capacity(list->capacity, rb_checked_add_size(list->count, 1), 64);
        list->items = rb_reallocate_array(list->items, list->capacity, sizeof(Token));
    }
    list->items[list->count++] = item;
}

static void push_expr(ExprList *list, Expr *item) {
    if (list->count == list->capacity) {
        list->capacity = rb_grow_capacity(list->capacity, rb_checked_add_size(list->count, 1), 8);
        list->items = rb_reallocate_array(list->items, list->capacity, sizeof(Expr *));
    }
    list->items[list->count++] = item;
}

static void push_stmt(StmtList *list, Stmt *item) {
    if (list->count == list->capacity) {
        list->capacity = rb_grow_capacity(list->capacity, rb_checked_add_size(list->count, 1), 16);
        list->items = rb_reallocate_array(list->items, list->capacity, sizeof(Stmt *));
    }
    list->items[list->count++] = item;
}

static void push_name(NameList *list, char *item) {
    if (list->count == list->capacity) {
        list->capacity = rb_grow_capacity(list->capacity, rb_checked_add_size(list->count, 1), 8);
        list->items = rb_reallocate_array(list->items, list->capacity, sizeof(char *));
    }
    list->items[list->count++] = item;
}

static void add_diagnostic(RbCompilation *output, Location at, const char *message) {
    RbDiagnosticList *list = &output->diagnostics;
    if (list->count >= RB_MAX_DIAGNOSTICS) return;
    if (list->count == RB_MAX_DIAGNOSTICS - 1U) message = "The compiler stopped reporting errors after reaching the diagnostic limit.";
    if (list->count == list->capacity) {
        list->capacity = rb_grow_capacity(list->capacity, rb_checked_add_size(list->count, 1), 16);
        list->items = rb_reallocate_array(list->items, list->capacity, sizeof(RbDiagnostic));
    }
    list->items[list->count++] = (RbDiagnostic) {
        rb_duplicate_string(at.path), at.file_id, at.line, at.column, rb_duplicate_string(message)
    };
}

static void add_diagnostic_format(RbCompilation *output, Location at, const char *format, const char *value) {
    char *message = rb_format(format, value);
    add_diagnostic(output, at, message);
    free(message);
}

typedef struct Lexer {
    CompileContext *context;
    const char *text, *path;
    size_t length, position;
    int file_id, line, column;
    TokenList tokens;
} Lexer;

static char lexer_current(const Lexer *lexer) { return lexer->position < lexer->length ? lexer->text[lexer->position] : 0; }
static char lexer_peek(const Lexer *lexer, size_t offset) { return lexer->position < lexer->length && offset < lexer->length - lexer->position ? lexer->text[lexer->position + offset] : 0; }
static Location lexer_location(const Lexer *lexer) { return (Location) { lexer->file_id, lexer->line, lexer->column, lexer->path }; }
static void lexer_advance(Lexer *lexer) { if (lexer->position < lexer->length) { lexer->position++; lexer->column++; } }

static TokenKind keyword_kind(const char *text) {
    if (!strcmp(text, "true")) return TK_TRUE;
    if (!strcmp(text, "false")) return TK_FALSE;
    if (!strcmp(text, "none")) return TK_NONE;
    if (!strcmp(text, "when")) return TK_WHEN;
    if (!strcmp(text, "ret")) return TK_RETURN;
    if (!strcmp(text, "f")) return TK_FOR;
    if (!strcmp(text, "in")) return TK_IN;
    if (!strcmp(text, "el")) return TK_ELSE;
    if (!strcmp(text, "bre")) return TK_BREAK;
    if (!strcmp(text, "cont")) return TK_CONTINUE;
    if (!strcmp(text, "global")) return TK_GLOBAL;
    if (!strcmp(text, "use")) return TK_IMPORT;
    return TK_IDENTIFIER;
}

typedef struct Operator { const char *text; TokenKind kind; } Operator;
static const Operator operators[] = {
    {"+++", TK_INCREMENT}, {"---", TK_DECREMENT}, {"++", TK_CONCAT}, {"--", TK_SPLIT},
    {"<<", TK_LESS}, {">>", TK_GREATER}, {"<=", TK_LESS_EQUAL}, {">=", TK_GREATER_EQUAL},
    {"==", TK_EQUAL}, {"!=", TK_NOT_EQUAL}, {"..", TK_RANGE}, {"(", TK_LPAREN},
    {")", TK_RPAREN}, {"[", TK_LBRACKET}, {"]", TK_RBRACKET}, {",", TK_COMMA},
    {"<", TK_BLOCK_OPEN}, {">", TK_BLOCK_CLOSE}, {"=", TK_ASSIGN}, {"+", TK_PLUS},
    {"-", TK_MINUS}, {"/", TK_SLASH}, {"*", TK_STAR}, {"@", TK_AND}, {"$", TK_OR}, {"#", TK_NOT}
};

static const char *token_description(TokenKind kind) {
    if (kind == TK_IDENTIFIER) return "identifier";
    if (kind == TK_INTEGER || kind == TK_FLOAT) return "number";
    if (kind == TK_STRING) return "string literal";
    if (kind == TK_END) return "end of file";
    if (kind == TK_NEWLINE) return "new line";
    return "operator or keyword";
}

static TokenList lex_source(CompileContext *context, const char *text, size_t length, const char *path, int file_id) {
    Lexer lexer = { context, text, path, length, 0, file_id, 1, 1, {0} };
    if (length >= 3 && (uint8_t)text[0] == 0xef && (uint8_t)text[1] == 0xbb && (uint8_t)text[2] == 0xbf) lexer.position = 3;
    while (lexer.position < lexer.length) {
        if (lexer.tokens.count >= RB_MAX_SOURCE_TOKENS - 1U) {
            add_diagnostic(context->output, lexer_location(&lexer), "The source token limit was exceeded.");
            lexer.position = lexer.length;
            break;
        }
        Location at = lexer_location(&lexer);
        char ch = lexer_current(&lexer);
        if (ch == ' ' || ch == '\t' || ch == '\f') { lexer_advance(&lexer); continue; }
        if (ch == '\r' || ch == '\n') {
            if (ch == '\r') lexer_advance(&lexer);
            if (lexer_current(&lexer) == '\n') lexer_advance(&lexer);
            lexer.line++; lexer.column = 1;
            push_token(&lexer.tokens, (Token) { TK_NEWLINE, arena_string(&context->arena, "\n"), 0, at });
            continue;
        }
        if (ch == ';' && lexer_peek(&lexer, 1) == ';') {
            while (lexer.position < lexer.length && lexer_current(&lexer) != '\r' && lexer_current(&lexer) != '\n') lexer_advance(&lexer);
            continue;
        }
        if (isalpha((unsigned char)ch) || ch == '_') {
            size_t start = lexer.position;
            while (isalnum((unsigned char)lexer_current(&lexer)) || lexer_current(&lexer) == '_') lexer_advance(&lexer);
            char *value = arena_bytes(&context->arena, text + start, lexer.position - start);
            push_token(&lexer.tokens, (Token) { keyword_kind(value), value, 0, at });
            continue;
        }
        if (isdigit((unsigned char)ch)) {
            size_t start = lexer.position;
            bool decimal = false;
            while (isdigit((unsigned char)lexer_current(&lexer))) lexer_advance(&lexer);
            if (lexer_current(&lexer) == '.' && lexer_peek(&lexer, 1) != '.' && isdigit((unsigned char)lexer_peek(&lexer, 1))) {
                decimal = true; lexer_advance(&lexer);
                while (isdigit((unsigned char)lexer_current(&lexer))) lexer_advance(&lexer);
            }
            if (lexer_current(&lexer) == 'e' || lexer_current(&lexer) == 'E') {
                decimal = true; lexer_advance(&lexer);
                if (lexer_current(&lexer) == '+' || lexer_current(&lexer) == '-') lexer_advance(&lexer);
                if (!isdigit((unsigned char)lexer_current(&lexer))) add_diagnostic(context->output, at, "A decimal exponent must contain digits.");
                while (isdigit((unsigned char)lexer_current(&lexer))) lexer_advance(&lexer);
            }
            char *value = arena_bytes(&context->arena, text + start, lexer.position - start);
            double number = 0;
            if (decimal) {
                errno = 0; number = strtod(value, NULL);
                if (errno == ERANGE || !isfinite(number)) add_diagnostic(context->output, at, "The decimal literal is outside the finite supported range.");
            }
            push_token(&lexer.tokens, (Token) { decimal ? TK_FLOAT : TK_INTEGER, value, number, at });
            continue;
        }
        if (ch == '"') {
            lexer_advance(&lexer);
            size_t maximum = lexer.length - lexer.position + 1, used = 0;
            char *value = arena_alloc(&context->arena, maximum);
            bool terminated = false;
            while (lexer.position < lexer.length) {
                ch = lexer_current(&lexer);
                if (ch == '"') { lexer_advance(&lexer); terminated = true; break; }
                if (ch == '\r' || ch == '\n') { add_diagnostic(context->output, at, "Strings cannot cross a line."); break; }
                if (ch == '\\') {
                    lexer_advance(&lexer); ch = lexer_current(&lexer);
                    if (!ch) break;
                    lexer_advance(&lexer);
                    if (ch == 'n') ch = '\n'; else if (ch == 'r') ch = '\r'; else if (ch == 't') ch = '\t';
                } else lexer_advance(&lexer);
                value[used++] = ch;
            }
            value[used] = 0;
            if (!terminated) add_diagnostic(context->output, at, "Unterminated string.");
            push_token(&lexer.tokens, (Token) { TK_STRING, value, 0, at });
            continue;
        }
        bool found = false;
        for (size_t i = 0; i < sizeof(operators) / sizeof(operators[0]); i++) {
            size_t op_length = strlen(operators[i].text);
            if (lexer.position <= lexer.length && op_length <= lexer.length - lexer.position && !memcmp(text + lexer.position, operators[i].text, op_length)) {
                for (size_t j = 0; j < op_length; j++) lexer_advance(&lexer);
                push_token(&lexer.tokens, (Token) { operators[i].kind, arena_string(&context->arena, operators[i].text), 0, at });
                found = true; break;
            }
        }
        if (!found) {
            char shown[2] = { ch, 0 };
            add_diagnostic_format(context->output, at, "Unexpected character '%s'.", shown);
            lexer_advance(&lexer);
        }
    }
    push_token(&lexer.tokens, (Token) { TK_END, arena_string(&context->arena, ""), 0, lexer_location(&lexer) });
    return lexer.tokens;
}

typedef struct Parser {
    CompileContext *context;
    TokenList tokens;
    size_t position;
    int block_depth;
    uint32_t expression_depth;
    bool depth_error;
} Parser;

static Token *parser_current(Parser *parser) { return &parser->tokens.items[parser->position < parser->tokens.count ? parser->position : parser->tokens.count - 1]; }
static Token *parser_peek(Parser *parser, size_t offset) { size_t i = parser->position; if (i < parser->tokens.count && offset < parser->tokens.count - i) i += offset; else i = parser->tokens.count - 1; return &parser->tokens.items[i]; }
static Token *parser_take(Parser *parser) { Token *token = parser_current(parser); if (parser->position < parser->tokens.count) parser->position++; return token; }
static bool parser_match(Parser *parser, TokenKind kind) { if (parser_current(parser)->kind != kind) return false; parser_take(parser); return true; }
static void parser_error(Parser *parser, Token *token, const char *message) { add_diagnostic(parser->context->output, token->at, message); }
static Token *parser_expect(Parser *parser, TokenKind kind, const char *message) { Token *token = parser_current(parser); if (token->kind == kind) return parser_take(parser); parser_error(parser, token, message); return token; }
static void parser_newlines(Parser *parser) { while (parser_match(parser, TK_NEWLINE)) {} }
static Expr *parse_expression(Parser *parser, int parent_precedence);
static Expr *parse_expression_inner(Parser *parser, int parent_precedence);
static Stmt *parse_statement(Parser *parser, bool top_level);

static Expr *new_expr(Parser *parser, ExprKind kind, Location at) {
    Expr *result = arena_alloc(&parser->context->arena, sizeof(Expr));
    result->kind = kind; result->at = at; result->depth = 1; return result;
}

static void set_expression_depth(Parser *parser, Expr *expression, uint32_t child_depth) {
    expression->depth = child_depth == UINT32_MAX ? UINT32_MAX : child_depth + 1U;
    if (expression->depth > parser->context->options.max_parse_depth && !parser->depth_error) {
        parser->depth_error = true;
        parser_error(parser, parser_current(parser), "The expression tree-depth limit was exceeded.");
        parser->position = parser->tokens.count - 1;
    }
}

static Stmt *new_stmt(Parser *parser, StmtKind kind, Location at) {
    Stmt *result = arena_alloc(&parser->context->arena, sizeof(Stmt));
    result->kind = kind; result->at = at; return result;
}

static int unary_precedence(TokenKind kind) { return kind == TK_NOT || kind == TK_MINUS ? 8 : 0; }
static int binary_precedence(TokenKind kind) {
    if (kind == TK_OR) return 1;
    if (kind == TK_AND) return 2;
    if (kind == TK_EQUAL || kind == TK_NOT_EQUAL) return 3;
    if (kind == TK_LESS || kind == TK_GREATER || kind == TK_LESS_EQUAL || kind == TK_GREATER_EQUAL) return 4;
    if (kind == TK_RANGE) return 5;
    if (kind == TK_PLUS || kind == TK_MINUS || kind == TK_CONCAT) return 6;
    if (kind == TK_STAR || kind == TK_SLASH) return 7;
    return 0;
}

static Expr *parse_primary(Parser *parser) {
    Token *token = parser_take(parser);
    Expr *result;
    if (token->kind == TK_INTEGER || token->kind == TK_FLOAT || token->kind == TK_STRING ||
        token->kind == TK_TRUE || token->kind == TK_FALSE || token->kind == TK_NONE) {
        result = new_expr(parser, EX_LITERAL, token->at);
        result->as.literal.text = token->text;
        result->as.literal.number = token->number;
        result->as.literal.boolean = token->kind == TK_TRUE;
        result->as.literal.kind = token->kind == TK_INTEGER ? LIT_INTEGER : token->kind == TK_FLOAT ? LIT_FLOAT :
            token->kind == TK_STRING ? LIT_STRING : token->kind == TK_NONE ? LIT_NONE : LIT_BOOLEAN;
        return result;
    }
    if (token->kind == TK_IDENTIFIER) { result = new_expr(parser, EX_NAME, token->at); result->as.name = token->text; return result; }
    if (token->kind == TK_LPAREN) {
        result = parse_expression(parser, 0); parser_expect(parser, TK_RPAREN, "Expected ')' after the expression."); return result;
    }
    if (token->kind == TK_LBRACKET) {
        result = new_expr(parser, EX_ARRAY, token->at);
        if (parser_current(parser)->kind != TK_RBRACKET) {
            do { push_expr(&result->as.list, parse_expression(parser, 0)); } while (parser_match(parser, TK_COMMA));
        }
        parser_expect(parser, TK_RBRACKET, "Expected ']' after array values.");
        uint32_t depth = 0; for (size_t i = 0; i < result->as.list.count; i++) if (result->as.list.items[i]->depth > depth) depth = result->as.list.items[i]->depth;
        set_expression_depth(parser, result, depth); return result;
    }
    parser_error(parser, token, "Expected an expression.");
    result = new_expr(parser, EX_LITERAL, token->at); result->as.literal.kind = LIT_NONE; return result;
}

static Expr *parse_expression_inner(Parser *parser, int parent_precedence) {
    Expr *left;
    int unary = unary_precedence(parser_current(parser)->kind);
    if (unary && unary >= parent_precedence) {
        Token *op = parser_take(parser); left = new_expr(parser, EX_UNARY, op->at);
        left->as.unary.op = op->kind; left->as.unary.operand = parse_expression(parser, unary); set_expression_depth(parser, left, left->as.unary.operand->depth);
    } else left = parse_primary(parser);
    for (;;) {
        if (parser_match(parser, TK_LPAREN)) {
            Expr *call = new_expr(parser, EX_CALL, parser->tokens.items[parser->position - 1].at); call->as.call.target = left;
            if (parser_current(parser)->kind != TK_RPAREN) do { push_expr(&call->as.call.arguments, parse_expression(parser, 0)); } while (parser_match(parser, TK_COMMA));
            parser_expect(parser, TK_RPAREN, "Expected ')' after arguments."); uint32_t depth = left->depth;
            for (size_t i = 0; i < call->as.call.arguments.count; i++) if (call->as.call.arguments.items[i]->depth > depth) depth = call->as.call.arguments.items[i]->depth;
            set_expression_depth(parser, call, depth); left = call; continue;
        }
        if (parser_match(parser, TK_LBRACKET)) {
            Expr *index = new_expr(parser, EX_INDEX, parser->tokens.items[parser->position - 1].at); index->as.index.target = left;
            index->as.index.index = parse_expression(parser, 0); parser_expect(parser, TK_RBRACKET, "Expected ']' after the index.");
            set_expression_depth(parser, index, left->depth > index->as.index.index->depth ? left->depth : index->as.index.index->depth); left = index; continue;
        }
        int precedence = binary_precedence(parser_current(parser)->kind);
        if (!precedence || precedence <= parent_precedence) break;
        Token *op = parser_take(parser); Expr *binary = new_expr(parser, EX_BINARY, op->at);
        binary->as.binary.left = left; binary->as.binary.op = op->kind; binary->as.binary.right = parse_expression(parser, precedence);
        set_expression_depth(parser, binary, left->depth > binary->as.binary.right->depth ? left->depth : binary->as.binary.right->depth); left = binary;
    }
    return left;
}

static Expr *parse_expression(Parser *parser, int parent_precedence) {
    if (parser->expression_depth >= parser->context->options.max_parse_depth) {
        Token *token = parser_current(parser);
        parser->depth_error = true;
        parser_error(parser, token, "The expression nesting limit was exceeded.");
        parser->position = parser->tokens.count - 1;
        Expr *result = new_expr(parser, EX_LITERAL, token->at);
        result->as.literal.kind = LIT_NONE;
        return result;
    }
    parser->expression_depth++;
    Expr *result = parse_expression_inner(parser, parent_precedence);
    parser->expression_depth--;
    return result;
}

static bool looks_like_function(Parser *parser) {
    size_t i = parser->position + 1;
    if (i >= parser->tokens.count || parser->tokens.items[i++].kind != TK_LPAREN) return false;
    if (i < parser->tokens.count && parser->tokens.items[i].kind != TK_RPAREN) {
        for (;;) {
            if (i >= parser->tokens.count || parser->tokens.items[i++].kind != TK_IDENTIFIER) return false;
            if (i < parser->tokens.count && parser->tokens.items[i].kind == TK_COMMA) { i++; continue; }
            break;
        }
    }
    return i + 1 < parser->tokens.count && parser->tokens.items[i].kind == TK_RPAREN && parser->tokens.items[i + 1].kind == TK_BLOCK_OPEN;
}

static StmtList parse_block(Parser *parser, bool top_level) {
    StmtList result = {0};
    Token *opening = parser_expect(parser, TK_BLOCK_OPEN, "Expected '<' to start the block.");
    if ((uint32_t)parser->block_depth >= parser->context->options.max_parse_depth) {
        parser->depth_error = true;
        parser_error(parser, opening, "The block nesting limit was exceeded.");
        parser->position = parser->tokens.count - 1;
        return result;
    }
    parser->block_depth++; parser_newlines(parser);
    while (parser_current(parser)->kind != TK_BLOCK_CLOSE && parser_current(parser)->kind != TK_END) {
        size_t before = parser->position;
        push_stmt(&result, parse_statement(parser, top_level));
        TokenKind current = parser_current(parser)->kind;
        if (current != TK_NEWLINE && current != TK_END && current != TK_BLOCK_CLOSE) {
            add_diagnostic_format(parser->context->output, parser_current(parser)->at, "Expected the end of the statement, not a following %s.", token_description(parser_current(parser)->kind));
            while (parser_current(parser)->kind != TK_NEWLINE && parser_current(parser)->kind != TK_BLOCK_CLOSE && parser_current(parser)->kind != TK_END) parser_take(parser);
        }
        parser_newlines(parser);
        if (parser->position == before) parser_take(parser);
    }
    parser_expect(parser, TK_BLOCK_CLOSE, "Expected '>' to end the block."); parser->block_depth--; return result;
}

static Stmt *parse_statement(Parser *parser, bool top_level) {
    Token *token = parser_current(parser);
    if (parser_match(parser, TK_IMPORT)) {
        Stmt *result = new_stmt(parser, ST_IMPORT, token->at);
        if (!top_level) parser_error(parser, token, "Imports are only allowed at the top level.");
        result->as.import.path = parser_expect(parser, TK_STRING, "Expected a quoted .rbplz path after 'use'.")->text; return result;
    }
    if (parser_match(parser, TK_GLOBAL)) {
        Stmt *result = new_stmt(parser, ST_GLOBAL, token->at);
        if (top_level) parser_error(parser, token, "'global' is only used inside functions.");
        result->as.name = parser_expect(parser, TK_IDENTIFIER, "Expected a variable name after 'global'.")->text; return result;
    }
    if (parser_match(parser, TK_RETURN)) {
        Stmt *result = new_stmt(parser, ST_RETURN, token->at); TokenKind current = parser_current(parser)->kind;
        if (top_level) parser_error(parser, token, "'ret' is only allowed inside a function.");
        result->as.return_value.value = current == TK_NEWLINE || current == TK_END || current == TK_BLOCK_CLOSE ? NULL : parse_expression(parser, 0); return result;
    }
    if (parser_match(parser, TK_BREAK)) return new_stmt(parser, ST_BREAK, token->at);
    if (parser_match(parser, TK_CONTINUE)) return new_stmt(parser, ST_CONTINUE, token->at);
    if (parser_match(parser, TK_WHEN)) {
        Stmt *result = new_stmt(parser, ST_WHILE, token->at); parser_expect(parser, TK_LPAREN, "Expected '(' after 'when'.");
        result->as.while_loop.condition = parse_expression(parser, 0); parser_expect(parser, TK_RPAREN, "Expected ')' after the expression.");
        result->as.while_loop.body = parse_block(parser, top_level); return result;
    }
    if (parser_match(parser, TK_FOR)) {
        Stmt *result = new_stmt(parser, ST_FOR, token->at); parser_expect(parser, TK_LPAREN, "Expected '(' after 'f'.");
        result->as.for_loop.variable = parser_expect(parser, TK_IDENTIFIER, "Expected the loop variable.")->text;
        parser_expect(parser, TK_IN, "Expected 'in' after the loop variable."); result->as.for_loop.iterable = parse_expression(parser, 0);
        parser_expect(parser, TK_RPAREN, "Expected ')' after the loop source."); result->as.for_loop.body = parse_block(parser, top_level); return result;
    }
    if (token->kind == TK_STAR && parser_peek(parser, 1)->kind == TK_LPAREN) {
        parser_take(parser); Stmt *result = new_stmt(parser, ST_IF, token->at); parser_expect(parser, TK_LPAREN, "Expected '('.");
        result->as.branch.condition = parse_expression(parser, 0); parser_expect(parser, TK_RPAREN, "Expected ')' after the expression.");
        result->as.branch.then_body = parse_block(parser, top_level);
        size_t before = parser->position; parser_newlines(parser);
        if (parser_match(parser, TK_ELSE)) { result->as.branch.has_else = true; result->as.branch.else_body = parse_block(parser, top_level); }
        else parser->position = before;
        return result;
    }
    if (top_level && token->kind == TK_IDENTIFIER && looks_like_function(parser)) {
        Stmt *result = new_stmt(parser, ST_FUNCTION, token->at); result->as.function.name = parser_take(parser)->text;
        parser_expect(parser, TK_LPAREN, "Expected '('.");
        if (parser_current(parser)->kind != TK_RPAREN) do {
            Token *parameter = parser_expect(parser, TK_IDENTIFIER, "Expected a parameter name.");
            for (size_t i = 0; i < result->as.function.parameters.count; i++) if (!strcmp(result->as.function.parameters.items[i], parameter->text)) parser_error(parser, parameter, "A function parameter is repeated.");
            push_name(&result->as.function.parameters, parameter->text);
        } while (parser_match(parser, TK_COMMA));
        parser_expect(parser, TK_RPAREN, "Expected ')' after function parameters."); result->as.function.body = parse_block(parser, false); return result;
    }
    if (token->kind == TK_IDENTIFIER && parser_peek(parser, 1)->kind == TK_SPLIT) {
        Stmt *result = new_stmt(parser, ST_SPLIT, token->at); result->as.split.left = parser_take(parser)->text; parser_take(parser);
        if (parser_match(parser, TK_LPAREN)) { result->as.split.position = parse_expression(parser, 0); parser_expect(parser, TK_RPAREN, "Expected ')' after the split position."); }
        result->as.split.right = parser_expect(parser, TK_IDENTIFIER, "Expected the variable that receives the right string.")->text; return result;
    }
    Expr *expression = parse_expression(parser, 0);
    if (parser_match(parser, TK_ASSIGN)) {
        Stmt *result = new_stmt(parser, ST_ASSIGN, expression->at); result->as.assign.target = expression; result->as.assign.value = parse_expression(parser, 0);
        if (expression->kind != EX_NAME && expression->kind != EX_INDEX) parser_error(parser, token, "The left side of '=' must be a variable or array element."); return result;
    }
    if (parser_match(parser, TK_INCREMENT) || parser_match(parser, TK_DECREMENT)) {
        TokenKind op = parser->tokens.items[parser->position - 1].kind; Stmt *result = new_stmt(parser, ST_INCREMENT, expression->at);
        result->as.increment.target = expression; result->as.increment.amount = op == TK_INCREMENT ? 1 : -1; return result;
    }
    Stmt *result = new_stmt(parser, ST_EXPRESSION, expression->at); result->as.expression = expression; return result;
}

static StmtList parse_tokens(CompileContext *context, TokenList tokens) {
    Parser parser = { context, tokens, 0, 0, 0, false }; StmtList result = {0}; parser_newlines(&parser);
    while (parser_current(&parser)->kind != TK_END) {
        size_t before = parser.position; push_stmt(&result, parse_statement(&parser, true));
        TokenKind current = parser_current(&parser)->kind;
        if (current != TK_NEWLINE && current != TK_END) {
            add_diagnostic_format(context->output, parser_current(&parser)->at, "Expected the end of the statement, not a following %s.", token_description(parser_current(&parser)->kind));
            while (parser_current(&parser)->kind != TK_NEWLINE && parser_current(&parser)->kind != TK_END) parser_take(&parser);
        }
        parser_newlines(&parser); if (parser.position == before) parser_take(&parser);
    }
    free(tokens.items); return result;
}

static void push_unit(UnitList *list, SourceUnit *item) {
    if (list->count == list->capacity) { list->capacity = rb_grow_capacity(list->capacity, rb_checked_add_size(list->count, 1), 8); list->items = rb_reallocate_array(list->items, list->capacity, sizeof(SourceUnit *)); }
    list->items[list->count++] = item;
}

static void push_source_file(RbStringList *list, const char *path) {
    if (list->count == list->capacity) { list->capacity = rb_grow_capacity(list->capacity, rb_checked_add_size(list->count, 1), 8); list->items = rb_reallocate_array(list->items, list->capacity, sizeof(char *)); }
    list->items[list->count++] = rb_duplicate_string(path);
}

static bool source_known(UnitList *list, const char *path) {
    for (size_t i = 0; i < list->count; i++) if (rb_string_equal_path(list->items[i]->path, path)) return true;
    return false;
}

static bool path_character_equal(char left, char right) {
#ifdef _WIN32
    return tolower((unsigned char)left) == tolower((unsigned char)right);
#else
    return left == right;
#endif
}

static bool path_is_within(const char *root, const char *path) {
    size_t length = strlen(root);
    while (length > 1 && (root[length - 1] == '/' || root[length - 1] == '\\')) length--;
    for (size_t i = 0; i < length; i++) if (!path[i] || !path_character_equal(root[i], path[i])) return false;
    return !path[length] || path[length] == '/' || path[length] == '\\';
}

static bool import_name_valid(const char *path) {
    size_t length = strlen(path);
    if (length < 7) return false;
#ifdef _WIN32
    return _stricmp(path + length - 6, ".rbplz") == 0;
#else
    return strcmp(path + length - 6, ".rbplz") == 0;
#endif
}

static void load_source(CompileContext *context, const char *input_path, Location *import_at, NameList *visiting) {
    char *full = rb_canonical_existing_path(input_path);
    Location fallback = { (int)context->units.count, 1, 1, full ? full : input_path };
    if (!full) { add_diagnostic(context->output, import_at ? *import_at : fallback, "Cannot resolve the source path."); return; }
    if (!path_is_within(context->import_root, full)) {
        add_diagnostic(context->output, import_at ? *import_at : fallback, "The source path is outside the allowed import root."); free(full); return;
    }
    if (source_known(&context->units, full)) { free(full); return; }
    for (size_t i = 0; i < visiting->count; i++) if (rb_string_equal_path(visiting->items[i], full)) {
        add_diagnostic(context->output, import_at ? *import_at : fallback, "Import cycle detected."); free(full); return;
    }
    if (visiting->count >= context->options.max_import_depth) {
        add_diagnostic(context->output, import_at ? *import_at : fallback, "The import nesting limit was exceeded."); free(full); return;
    }
    if (context->output->source_files.count >= RB_MAX_SOURCE_FILES) {
        add_diagnostic(context->output, import_at ? *import_at : fallback, "The source-file limit was exceeded."); free(full); return;
    }
    push_name(visiting, full);
    size_t length; uint8_t *bytes = rb_read_file_limited(full, context->options.max_source_bytes, &length);
    if (!bytes) { add_diagnostic(context->output, import_at ? *import_at : fallback, "Cannot read the source file within the configured size limit."); visiting->count--; free(full); return; }
    if (length > context->options.max_total_source_bytes - context->total_source_bytes) {
        add_diagnostic(context->output, import_at ? *import_at : fallback, "The total source-size limit was exceeded."); free(bytes); visiting->count--; free(full); return;
    }
    if (!valid_utf8_source(bytes, length)) {
        add_diagnostic(context->output, import_at ? *import_at : fallback, "The source file is not valid UTF-8 or contains a null byte."); free(bytes); visiting->count--; free(full); return;
    }
    context->total_source_bytes += length;
    SourceUnit *unit = arena_alloc(&context->arena, sizeof(SourceUnit));
    unit->path = arena_string(&context->arena, full); unit->file_id = (int)context->output->source_files.count;
    push_source_file(&context->output->source_files, full);
    unit->statements = parse_tokens(context, lex_source(context, (char *)bytes, length, unit->path, unit->file_id)); free(bytes);
    char *directory = rb_directory_name(full);
    for (size_t i = 0; i < unit->statements.count; i++) if (unit->statements.items[i]->kind == ST_IMPORT) {
        Stmt *statement = unit->statements.items[i];
        if (!import_name_valid(statement->as.import.path)) { add_diagnostic(context->output, statement->at, "Imports require a nonempty .rbplz path."); continue; }
        char *joined = rb_join_path(directory, statement->as.import.path);
        load_source(context, joined, &statement->at, visiting); free(joined);
    }
    free(directory); visiting->count--; free(full); push_unit(&context->units, unit);
}

typedef struct Symbol { char *name; int arity, slot; char *id; Stmt *statement; } Symbol;
typedef struct Symbols { Symbol *items; size_t count, capacity; } Symbols;

static Symbol *push_symbol(Symbols *list, Symbol value) {
    if (list->count == list->capacity) { list->capacity = rb_grow_capacity(list->capacity, rb_checked_add_size(list->count, 1), 16); list->items = rb_reallocate_array(list->items, list->capacity, sizeof(Symbol)); }
    list->items[list->count] = value; return &list->items[list->count++];
}

static Symbol *find_symbol(Symbols *list, const char *name, int arity) {
    for (size_t i = 0; i < list->count; i++) if (!strcmp(list->items[i].name, name) && list->items[i].arity == arity) return &list->items[i];
    return NULL;
}

static bool name_in(NameList *list, const char *name) { for (size_t i = 0; i < list->count; i++) if (!strcmp(list->items[i], name)) return true; return false; }
static void add_unique_name(NameList *list, char *name) { if (!name_in(list, name)) push_name(list, name); }

static void collect_assigned(Stmt *statement, NameList *names) {
    if (statement->kind == ST_ASSIGN) {
        Expr *target = statement->as.assign.target;
        if (target->kind == EX_NAME) add_unique_name(names, target->as.name);
        else if (target->kind == EX_INDEX && target->as.index.target->kind == EX_NAME) add_unique_name(names, target->as.index.target->as.name);
    } else if (statement->kind == ST_INCREMENT && statement->as.increment.target->kind == EX_NAME) add_unique_name(names, statement->as.increment.target->as.name);
    else if (statement->kind == ST_SPLIT) { add_unique_name(names, statement->as.split.left); add_unique_name(names, statement->as.split.right); }
    else if (statement->kind == ST_FOR) {
        add_unique_name(names, statement->as.for_loop.variable);
        for (size_t i = 0; i < statement->as.for_loop.body.count; i++) collect_assigned(statement->as.for_loop.body.items[i], names);
    } else if (statement->kind == ST_IF) {
        for (size_t i = 0; i < statement->as.branch.then_body.count; i++) collect_assigned(statement->as.branch.then_body.items[i], names);
        for (size_t i = 0; i < statement->as.branch.else_body.count; i++) collect_assigned(statement->as.branch.else_body.items[i], names);
    } else if (statement->kind == ST_WHILE) for (size_t i = 0; i < statement->as.while_loop.body.count; i++) collect_assigned(statement->as.while_loop.body.items[i], names);
}

static void collect_global_declarations(StmtList body, NameList *names) {
    for (size_t i = 0; i < body.count; i++) {
        Stmt *statement = body.items[i];
        if (statement->kind == ST_GLOBAL) add_unique_name(names, statement->as.name);
        else if (statement->kind == ST_IF) { collect_global_declarations(statement->as.branch.then_body, names); collect_global_declarations(statement->as.branch.else_body, names); }
        else if (statement->kind == ST_WHILE) collect_global_declarations(statement->as.while_loop.body, names);
        else if (statement->kind == ST_FOR) collect_global_declarations(statement->as.for_loop.body, names);
    }
}

typedef struct JumpList { int *items; size_t count, capacity; } JumpList;
typedef struct LoopState { JumpList breaks, continues; struct LoopState *parent; } LoopState;
typedef struct FunctionCompiler {
    CompileContext *context; Symbols *functions; Symbols *globals; NameList locals, declared_globals;
    RbFunction *output; bool top_level; LoopState *loop;
} FunctionCompiler;

static void push_jump(JumpList *list, int value) {
    if (list->count == list->capacity) { list->capacity = rb_grow_capacity(list->capacity, rb_checked_add_size(list->count, 1), 8); list->items = rb_reallocate_array(list->items, list->capacity, sizeof(int)); }
    list->items[list->count++] = value;
}

static int emit(FunctionCompiler *compiler, RbOpCode code, int a, int b, Location at) {
    return rb_function_emit(compiler->output, (RbInstruction) { code, a, b, { at.file_id, at.line, at.column } });
}

static void patch_jump(FunctionCompiler *compiler, int instruction, int target) { compiler->output->instructions[instruction].a = target; }

static int add_constant(FunctionCompiler *compiler, RbConstantKind kind, const char *text, double number, bool boolean) {
    RbConstant value = { kind, text ? rb_duplicate_string(text) : NULL, number, boolean };
    return rb_function_add_constant(compiler->output, value);
}

static bool resolve_variable(FunctionCompiler *compiler, const char *name, int *slot) {
    if (compiler->top_level || name_in(&compiler->declared_globals, name)) {
        Symbol *global = find_symbol(compiler->globals, name, -1); if (!global) return false; *slot = ~global->slot; return true;
    }
    for (size_t i = 0; i < compiler->locals.count; i++) if (!strcmp(compiler->locals.items[i], name)) { *slot = (int)i; return true; }
    return false;
}

static int resolve_slot(FunctionCompiler *compiler, const char *name, Location at) {
    int slot; if (resolve_variable(compiler, name, &slot)) return slot;
    add_diagnostic_format(compiler->context->output, at, "Unknown variable '%s'. Assign it locally or declare it with 'global'.", name); return 0;
}

static void emit_load(FunctionCompiler *compiler, int slot, Location at) { emit(compiler, slot < 0 ? RB_OP_LOAD_GLOBAL : RB_OP_LOAD_LOCAL, slot < 0 ? ~slot : slot, 0, at); }
static void emit_store(FunctionCompiler *compiler, int slot, Location at) { emit(compiler, slot < 0 ? RB_OP_STORE_GLOBAL : RB_OP_STORE_LOCAL, slot < 0 ? ~slot : slot, 0, at); }
static void compile_expression(FunctionCompiler *compiler, Expr *expression);
static void compile_statements(FunctionCompiler *compiler, StmtList statements);

static RbOpCode binary_opcode(TokenKind kind) {
    if (kind == TK_PLUS) return RB_OP_ADD; if (kind == TK_MINUS) return RB_OP_SUBTRACT;
    if (kind == TK_STAR) return RB_OP_MULTIPLY; if (kind == TK_SLASH) return RB_OP_DIVIDE;
    if (kind == TK_CONCAT) return RB_OP_CONCAT; if (kind == TK_RANGE) return RB_OP_MAKE_RANGE;
    if (kind == TK_LESS) return RB_OP_LESS; if (kind == TK_GREATER) return RB_OP_GREATER;
    if (kind == TK_LESS_EQUAL) return RB_OP_LESS_EQUAL; if (kind == TK_GREATER_EQUAL) return RB_OP_GREATER_EQUAL;
    if (kind == TK_EQUAL) return RB_OP_EQUAL; return RB_OP_NOT_EQUAL;
}

static void compile_call(FunctionCompiler *compiler, Expr *expression) {
    Expr *target = expression->as.call.target; ExprList arguments = expression->as.call.arguments;
    if (target->kind == EX_NAME && !strcmp(target->as.name, "pr")) {
        for (size_t i = 0; i < arguments.count; i++) compile_expression(compiler, arguments.items[i]);
        emit(compiler, RB_OP_PRINT, (int)arguments.count, 0, expression->at); return;
    }
    if (target->kind == EX_NAME && rb_intrinsic_arity(target->as.name) >= 0) {
        int arity = rb_intrinsic_arity(target->as.name);
        if ((int)arguments.count != arity) {
            char *message = rb_format("Built-in '%s' requires %d argument(s), but received %d.", target->as.name, arity, (int)arguments.count);
            add_diagnostic(compiler->context->output, expression->at, message); free(message); emit(compiler, RB_OP_PUSH_NULL, 0, 0, expression->at); return;
        }
        for (size_t i = 0; i < arguments.count; i++) compile_expression(compiler, arguments.items[i]);
        emit(compiler, RB_OP_CALL_INTRINSIC, add_constant(compiler, RB_CONSTANT_STRING, target->as.name, 0, false), (int)arguments.count, expression->at); return;
    }
    if (target->kind == EX_NAME) {
        int ignored;
        if (!resolve_variable(compiler, target->as.name, &ignored)) {
            Symbol *function = find_symbol(compiler->functions, target->as.name, (int)arguments.count);
            if (!function) {
                char *message = rb_format("No function '%s' accepts %d argument(s).", target->as.name, (int)arguments.count);
                add_diagnostic(compiler->context->output, expression->at, message); free(message); emit(compiler, RB_OP_PUSH_NULL, 0, 0, expression->at); return;
            }
            for (size_t i = 0; i < arguments.count; i++) compile_expression(compiler, arguments.items[i]);
            emit(compiler, RB_OP_CALL_KNOWN, add_constant(compiler, RB_CONSTANT_OPAQUE_ID, function->id, 0, false), (int)arguments.count, expression->at); return;
        }
    }
    compile_expression(compiler, target);
    for (size_t i = 0; i < arguments.count; i++) compile_expression(compiler, arguments.items[i]);
    emit(compiler, RB_OP_CALL_DYNAMIC, (int)arguments.count, 0, expression->at);
}

static void compile_logical(FunctionCompiler *compiler, Expr *expression) {
    compile_expression(compiler, expression->as.binary.left);
    if (expression->as.binary.op == TK_AND) {
        int false_jump = emit(compiler, RB_OP_JUMP_IF_FALSE, -1, 0, expression->at);
        compile_expression(compiler, expression->as.binary.right); emit(compiler, RB_OP_NOT, 0, 0, expression->at); emit(compiler, RB_OP_NOT, 0, 0, expression->at);
        int end = emit(compiler, RB_OP_JUMP, -1, 0, expression->at); patch_jump(compiler, false_jump, (int)compiler->output->instruction_count);
        emit(compiler, RB_OP_PUSH_CONSTANT, add_constant(compiler, RB_CONSTANT_BOOLEAN, NULL, 0, false), 0, expression->at); patch_jump(compiler, end, (int)compiler->output->instruction_count);
    } else {
        emit(compiler, RB_OP_NOT, 0, 0, expression->at); int true_jump = emit(compiler, RB_OP_JUMP_IF_FALSE, -1, 0, expression->at);
        compile_expression(compiler, expression->as.binary.right); emit(compiler, RB_OP_NOT, 0, 0, expression->at); emit(compiler, RB_OP_NOT, 0, 0, expression->at);
        int end = emit(compiler, RB_OP_JUMP, -1, 0, expression->at); patch_jump(compiler, true_jump, (int)compiler->output->instruction_count);
        emit(compiler, RB_OP_PUSH_CONSTANT, add_constant(compiler, RB_CONSTANT_BOOLEAN, NULL, 0, true), 0, expression->at); patch_jump(compiler, end, (int)compiler->output->instruction_count);
    }
}

static void compile_expression(FunctionCompiler *compiler, Expr *expression) {
    if (expression->kind == EX_LITERAL) {
        LiteralKind kind = expression->as.literal.kind;
        if (kind == LIT_NONE) emit(compiler, RB_OP_PUSH_NULL, 0, 0, expression->at);
        else emit(compiler, RB_OP_PUSH_CONSTANT, add_constant(compiler,
            kind == LIT_INTEGER ? RB_CONSTANT_INTEGER : kind == LIT_FLOAT ? RB_CONSTANT_FLOAT : kind == LIT_STRING ? RB_CONSTANT_STRING : RB_CONSTANT_BOOLEAN,
            kind == LIT_INTEGER || kind == LIT_STRING ? expression->as.literal.text : NULL, expression->as.literal.number, expression->as.literal.boolean), 0, expression->at);
    } else if (expression->kind == EX_NAME) {
        int slot;
        if (resolve_variable(compiler, expression->as.name, &slot)) emit_load(compiler, slot, expression->at);
        else {
            Symbol *choice = NULL; int choices = 0;
            for (size_t i = 0; i < compiler->functions->count; i++) if (!strcmp(compiler->functions->items[i].name, expression->as.name)) { choice = &compiler->functions->items[i]; choices++; }
            if (choices == 1) emit(compiler, RB_OP_LOAD_FUNCTION, add_constant(compiler, RB_CONSTANT_OPAQUE_ID, choice->id, 0, false), 0, expression->at);
            else add_diagnostic_format(compiler->context->output, expression->at, choices ? "Function value '%s' is ambiguous because it has overloads." : "Unknown variable or function '%s'.", expression->as.name);
        }
    } else if (expression->kind == EX_UNARY) {
        compile_expression(compiler, expression->as.unary.operand); emit(compiler, expression->as.unary.op == TK_NOT ? RB_OP_NOT : RB_OP_NEGATE, 0, 0, expression->at);
    } else if (expression->kind == EX_BINARY) {
        if (expression->as.binary.op == TK_AND || expression->as.binary.op == TK_OR) compile_logical(compiler, expression);
        else { compile_expression(compiler, expression->as.binary.left); compile_expression(compiler, expression->as.binary.right); emit(compiler, binary_opcode(expression->as.binary.op), 0, 0, expression->at); }
    } else if (expression->kind == EX_ARRAY) {
        for (size_t i = 0; i < expression->as.list.count; i++) compile_expression(compiler, expression->as.list.items[i]); emit(compiler, RB_OP_MAKE_ARRAY, (int)expression->as.list.count, 0, expression->at);
    } else if (expression->kind == EX_INDEX) {
        compile_expression(compiler, expression->as.index.target); compile_expression(compiler, expression->as.index.index); emit(compiler, RB_OP_GET_INDEX, 0, 0, expression->at);
    } else if (expression->kind == EX_CALL) compile_call(compiler, expression);
}

static void compile_statement(FunctionCompiler *compiler, Stmt *statement) {
    if (statement->kind == ST_IMPORT || statement->kind == ST_FUNCTION || statement->kind == ST_GLOBAL) return;
    if (statement->kind == ST_ASSIGN) {
        Expr *target = statement->as.assign.target;
        if (target->kind == EX_NAME) { compile_expression(compiler, statement->as.assign.value); emit_store(compiler, resolve_slot(compiler, target->as.name, target->at), target->at); }
        else if (target->kind == EX_INDEX && target->as.index.target->kind == EX_NAME) {
            compile_expression(compiler, target->as.index.index); compile_expression(compiler, statement->as.assign.value);
            emit(compiler, RB_OP_SET_INDEX_SLOT, resolve_slot(compiler, target->as.index.target->as.name, target->at), 0, statement->at);
        } else add_diagnostic(compiler->context->output, statement->at, "Nested index assignment is not supported yet.");
    } else if (statement->kind == ST_SPLIT) {
        if (statement->as.split.position) compile_expression(compiler, statement->as.split.position);
        emit(compiler, statement->as.split.position ? RB_OP_SPLIT_SLOT_AT : RB_OP_SPLIT_SLOT,
            resolve_slot(compiler, statement->as.split.left, statement->at), resolve_slot(compiler, statement->as.split.right, statement->at), statement->at);
    } else if (statement->kind == ST_INCREMENT) {
        if (statement->as.increment.target->kind != EX_NAME) add_diagnostic(compiler->context->output, statement->at, "Increment and decrement require a variable.");
        else { int slot = resolve_slot(compiler, statement->as.increment.target->as.name, statement->at); emit_load(compiler, slot, statement->at);
            emit(compiler, RB_OP_PUSH_CONSTANT, add_constant(compiler, RB_CONSTANT_INTEGER, "1", 0, false), 0, statement->at);
            emit(compiler, statement->as.increment.amount > 0 ? RB_OP_ADD : RB_OP_SUBTRACT, 0, 0, statement->at); emit_store(compiler, slot, statement->at); }
    } else if (statement->kind == ST_EXPRESSION) { compile_expression(compiler, statement->as.expression); emit(compiler, RB_OP_POP, 0, 0, statement->at); }
    else if (statement->kind == ST_IF) {
        compile_expression(compiler, statement->as.branch.condition); int otherwise = emit(compiler, RB_OP_JUMP_IF_FALSE, -1, 0, statement->at);
        compile_statements(compiler, statement->as.branch.then_body);
        if (!statement->as.branch.has_else) patch_jump(compiler, otherwise, (int)compiler->output->instruction_count);
        else { int end = emit(compiler, RB_OP_JUMP, -1, 0, statement->at); patch_jump(compiler, otherwise, (int)compiler->output->instruction_count); compile_statements(compiler, statement->as.branch.else_body); patch_jump(compiler, end, (int)compiler->output->instruction_count); }
    } else if (statement->kind == ST_WHILE) {
        int start = (int)compiler->output->instruction_count; compile_expression(compiler, statement->as.while_loop.condition); int exit = emit(compiler, RB_OP_JUMP_IF_FALSE, -1, 0, statement->at);
        LoopState loop = { {0}, {0}, compiler->loop }; compiler->loop = &loop; compile_statements(compiler, statement->as.while_loop.body);
        for (size_t i = 0; i < loop.continues.count; i++) patch_jump(compiler, loop.continues.items[i], start); emit(compiler, RB_OP_JUMP, start, 0, statement->at);
        int end = (int)compiler->output->instruction_count; patch_jump(compiler, exit, end); for (size_t i = 0; i < loop.breaks.count; i++) patch_jump(compiler, loop.breaks.items[i], end);
        compiler->loop = loop.parent; free(loop.breaks.items); free(loop.continues.items);
    } else if (statement->kind == ST_FOR) {
        int collection = (int)compiler->locals.count; push_name(&compiler->locals, ""); int index = (int)compiler->locals.count; push_name(&compiler->locals, "");
        compile_expression(compiler, statement->as.for_loop.iterable); emit(compiler, RB_OP_STORE_LOCAL, collection, 0, statement->at);
        emit(compiler, RB_OP_PUSH_CONSTANT, add_constant(compiler, RB_CONSTANT_INTEGER, "0", 0, false), 0, statement->at); emit(compiler, RB_OP_STORE_LOCAL, index, 0, statement->at);
        int start = (int)compiler->output->instruction_count; emit(compiler, RB_OP_LOAD_LOCAL, index, 0, statement->at); emit(compiler, RB_OP_LOAD_LOCAL, collection, 0, statement->at);
        emit(compiler, RB_OP_LENGTH, 0, 0, statement->at); emit(compiler, RB_OP_LESS, 0, 0, statement->at); int exit = emit(compiler, RB_OP_JUMP_IF_FALSE, -1, 0, statement->at);
        emit(compiler, RB_OP_LOAD_LOCAL, collection, 0, statement->at); emit(compiler, RB_OP_LOAD_LOCAL, index, 0, statement->at); emit(compiler, RB_OP_GET_INDEX, 0, 0, statement->at);
        emit_store(compiler, resolve_slot(compiler, statement->as.for_loop.variable, statement->at), statement->at);
        LoopState loop = { {0}, {0}, compiler->loop }; compiler->loop = &loop; compile_statements(compiler, statement->as.for_loop.body); int increment = (int)compiler->output->instruction_count;
        for (size_t i = 0; i < loop.continues.count; i++) patch_jump(compiler, loop.continues.items[i], increment);
        emit(compiler, RB_OP_LOAD_LOCAL, index, 0, statement->at); emit(compiler, RB_OP_PUSH_CONSTANT, add_constant(compiler, RB_CONSTANT_INTEGER, "1", 0, false), 0, statement->at);
        emit(compiler, RB_OP_ADD, 0, 0, statement->at); emit(compiler, RB_OP_STORE_LOCAL, index, 0, statement->at); emit(compiler, RB_OP_JUMP, start, 0, statement->at);
        int end = (int)compiler->output->instruction_count; patch_jump(compiler, exit, end); for (size_t i = 0; i < loop.breaks.count; i++) patch_jump(compiler, loop.breaks.items[i], end);
        compiler->loop = loop.parent; free(loop.breaks.items); free(loop.continues.items);
    } else if (statement->kind == ST_RETURN) {
        if (statement->as.return_value.value) compile_expression(compiler, statement->as.return_value.value); else emit(compiler, RB_OP_PUSH_NULL, 0, 0, statement->at); emit(compiler, RB_OP_RETURN, 0, 0, statement->at);
    } else if (statement->kind == ST_BREAK || statement->kind == ST_CONTINUE) {
        if (!compiler->loop) add_diagnostic(compiler->context->output, statement->at, statement->kind == ST_BREAK ? "'bre' is only allowed inside a loop." : "'cont' is only allowed inside a loop.");
        else push_jump(statement->kind == ST_BREAK ? &compiler->loop->breaks : &compiler->loop->continues, emit(compiler, RB_OP_JUMP, -1, 0, statement->at));
    }
}

static void compile_statements(FunctionCompiler *compiler, StmtList statements) { for (size_t i = 0; i < statements.count; i++) compile_statement(compiler, statements.items[i]); }

static RbFunction *compile_function(CompileContext *context, Symbols *functions, Symbols *globals, Stmt *statement, const char *id, bool top_level, StmtList body) {
    int parameters = statement ? (int)statement->as.function.parameters.count : 0;
    RbFunction *output = rb_function_create(id, parameters); FunctionCompiler compiler = { context, functions, globals, {0}, {0}, output, top_level, NULL };
    if (statement) for (size_t i = 0; i < statement->as.function.parameters.count; i++) push_name(&compiler.locals, statement->as.function.parameters.items[i]);
    if (!top_level) {
        collect_global_declarations(body, &compiler.declared_globals);
        for (size_t i = 0; i < compiler.declared_globals.count; i++) {
            char *name = compiler.declared_globals.items[i];
            if (name_in(&compiler.locals, name)) add_diagnostic_format(context->output, statement->at, "A parameter cannot also be the global variable '%s'.", name);
            if (!find_symbol(globals, name, -1)) add_diagnostic_format(context->output, statement->at, "Global variable '%s' does not exist at the top level.", name);
        }
        NameList assigned = {0}; for (size_t i = 0; i < body.count; i++) collect_assigned(body.items[i], &assigned);
        for (size_t i = 0; i < assigned.count; i++) if (!name_in(&compiler.declared_globals, assigned.items[i])) add_unique_name(&compiler.locals, assigned.items[i]); free(assigned.items);
    }
    compile_statements(&compiler, body); emit(&compiler, RB_OP_PUSH_NULL, 0, 0, statement ? statement->at : (Location){0,1,1,"<source>"}); emit(&compiler, RB_OP_RETURN, 0, 0, statement ? statement->at : (Location){0,1,1,"<source>"});
    output->local_count = (int)compiler.locals.count; free(compiler.locals.items); free(compiler.declared_globals.items); return output;
}

static void build_program(CompileContext *context, const char *main_path) {
    Symbols functions = {0}, globals = {0};
    char *normalized = rb_canonical_existing_path(main_path); if (!normalized) normalized = rb_full_path(main_path); if (!normalized) normalized = rb_duplicate_string(main_path);
#ifdef _WIN32
    for (char *p = normalized; *p; p++) *p = (char)toupper((unsigned char)*p);
#endif
    char *basis = rb_format("program:%s", normalized); char *program_id = rb_opaque_id(basis); free(basis); free(normalized);
    basis = rb_format("%s:entry", program_id); char *entry_id = rb_opaque_id(basis); free(basis);
    RbProgram *program = rb_allocate(sizeof(RbProgram)); program->program_id = program_id; program->entry_function_id = entry_id;
    StmtList top = {0};
    for (size_t u = 0; u < context->units.count; u++) for (size_t i = 0; i < context->units.items[u]->statements.count; i++) {
        Stmt *statement = context->units.items[u]->statements.items[i];
        if (statement->kind == ST_FUNCTION) {
            const char *name = statement->as.function.name; int arity = (int)statement->as.function.parameters.count;
            if (find_symbol(&functions, name, arity)) { add_diagnostic_format(context->output, statement->at, "A function with this name and arity is already declared: %s.", name); continue; }
            if (!strcmp(name, "pr") || rb_intrinsic_arity(name) >= 0) { add_diagnostic_format(context->output, statement->at, "The built-in name '%s' cannot be replaced.", name); continue; }
            basis = rb_format("%s:function:%s:%d", program_id, name, arity); char *id = rb_opaque_id(basis); free(basis);
            push_symbol(&functions, (Symbol) { statement->as.function.name, arity, 0, id, statement });
        } else if (statement->kind != ST_IMPORT) push_stmt(&top, statement);
    }
    NameList global_names = {0}; for (size_t i = 0; i < top.count; i++) collect_assigned(top.items[i], &global_names);
    for (size_t i = 0; i < global_names.count; i++) push_symbol(&globals, (Symbol) { global_names.items[i], -1, (int)i, NULL, NULL });
    program->global_count = (int)globals.count;
    for (size_t i = 0; i < functions.count; i++) {
        RbFunction *function = compile_function(context, &functions, &globals, functions.items[i].statement, functions.items[i].id, false, functions.items[i].statement->as.function.body);
        if (program->function_count == program->function_capacity) { program->function_capacity = rb_grow_capacity(program->function_capacity, rb_checked_add_size(program->function_count, 1), 8); program->functions = rb_reallocate_array(program->functions, program->function_capacity, sizeof(RbFunction *)); }
        program->functions[program->function_count++] = function;
    }
    RbFunction *entry = compile_function(context, &functions, &globals, NULL, entry_id, true, top);
    if (program->function_count == program->function_capacity) { program->function_capacity = rb_grow_capacity(program->function_capacity, rb_checked_add_size(program->function_count, 1), 8); program->functions = rb_reallocate_array(program->functions, program->function_capacity, sizeof(RbFunction *)); }
    program->functions[program->function_count++] = entry; context->output->program = program;
    for (size_t i = 0; i < functions.count; i++) free(functions.items[i].id);
    free(functions.items); free(globals.items); free(global_names.items); free(top.items);
}

RbCompilation rb_compile_file_with_options(const char *main_path, const RbCompileOptions *options) {
    RbCompilation output = {0}; CompileContext *context = rb_allocate(sizeof(CompileContext)); context->output = &output; output.internal = context;
    context->options = (RbCompileOptions) {
        options && options->import_root ? options->import_root : NULL,
        options && options->max_source_bytes ? options->max_source_bytes : RB_DEFAULT_SOURCE_BYTES,
        options && options->max_total_source_bytes ? options->max_total_source_bytes : RB_DEFAULT_TOTAL_SOURCE_BYTES,
        options && options->max_parse_depth ? options->max_parse_depth : RB_DEFAULT_PARSE_DEPTH,
        options && options->max_import_depth ? options->max_import_depth : RB_DEFAULT_IMPORT_DEPTH
    };
    Location start = {0, 1, 1, main_path};
    if (context->options.max_source_bytes > RB_MAX_FILE_BYTES || context->options.max_total_source_bytes > RB_MAX_FILE_BYTES
        || context->options.max_total_source_bytes < context->options.max_source_bytes
        || context->options.max_parse_depth > 4096U || context->options.max_import_depth > RB_MAX_SOURCE_FILES) {
        add_diagnostic(&output, start, "The compiler limits are invalid.");
        return output;
    }
    if (context->options.import_root) context->import_root = rb_canonical_existing_path(context->options.import_root);
    else {
        char *main_full = rb_canonical_existing_path(main_path);
        if (main_full) { context->import_root = rb_directory_name(main_full); free(main_full); }
    }
    if (!context->import_root) {
        add_diagnostic(&output, start, "Cannot resolve the allowed import root.");
        return output;
    }
    NameList visiting = {0}; load_source(context, main_path, NULL, &visiting); free(visiting.items);
    if (!output.diagnostics.count) build_program(context, main_path);
    return output;
}

RbCompilation rb_compile_file(const char *main_path) {
    return rb_compile_file_with_options(main_path, NULL);
}

void rb_print_diagnostics(const RbDiagnosticList *diagnostics) {
    for (size_t i = 0; i < diagnostics->count; i++) {
        RbDiagnostic *item = &diagnostics->items[i]; fprintf(stderr, "%s(%d,%d): %s\n", item->path, item->line, item->column, item->message);
    }
}

void rb_compilation_free(RbCompilation *compilation) {
    rb_program_free(compilation->program);
    for (size_t i = 0; i < compilation->source_files.count; i++) free(compilation->source_files.items[i]); free(compilation->source_files.items);
    for (size_t i = 0; i < compilation->diagnostics.count; i++) { free(compilation->diagnostics.items[i].path); free(compilation->diagnostics.items[i].message); } free(compilation->diagnostics.items);
    CompileContext *context = compilation->internal;
    if (context) { for (size_t i = 0; i < context->arena.count; i++) free(context->arena.items[i]); free(context->arena.items); free(context->units.items); free(context->import_root); free(context); }
    memset(compilation, 0, sizeof(*compilation));
}

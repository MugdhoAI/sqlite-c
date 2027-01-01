#include "parser.h"
#include "savepoint_name.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

typedef enum {
    TOK_END,
    TOK_WORD,
    TOK_NUMBER,
    TOK_STRING,
    TOK_LPAREN,
    TOK_RPAREN,
    TOK_COMMA,
    TOK_EQUALS,
    TOK_SEMICOLON,
    TOK_STAR,
    TOK_INVALID
} TokenKind;

typedef struct {
    const char *cursor;
    TokenKind kind;
    const char *start;
    size_t length;
    char text[SQLITE_EMAIL_MAX + 1U];
} Lexer;

static void lex_next(Lexer *lexer)
{
    const char *p = lexer->cursor;
    while (*p != '\0' && isspace((unsigned char)*p)) {
        ++p;
    }

    lexer->start = p;
    lexer->length = 0;
    lexer->text[0] = '\0';

    if (*p == '\0') {
        lexer->kind = TOK_END;
        lexer->cursor = p;
        return;
    }

    switch (*p) {
    case '(':
        lexer->kind = TOK_LPAREN;
        lexer->length = 1;
        lexer->cursor = p + 1;
        return;
    case ')':
        lexer->kind = TOK_RPAREN;
        lexer->length = 1;
        lexer->cursor = p + 1;
        return;
    case ',':
        lexer->kind = TOK_COMMA;
        lexer->length = 1;
        lexer->cursor = p + 1;
        return;
    case '=':
        lexer->kind = TOK_EQUALS;
        lexer->length = 1;
        lexer->cursor = p + 1;
        return;
    case ';':
        lexer->kind = TOK_SEMICOLON;
        lexer->length = 1;
        lexer->cursor = p + 1;
        return;
    case '*':
        lexer->kind = TOK_STAR;
        lexer->length = 1;
        lexer->cursor = p + 1;
        return;
    case '\'': {
        size_t out = 0;
        ++p;
        for (;;) {
            if (*p == '\0') {
                lexer->kind = TOK_INVALID;
                lexer->cursor = p;
                return;
            }
            if (*p == '\'') {
                if (p[1] == '\'') {
                    if (out >= SQLITE_EMAIL_MAX) {
                        lexer->kind = TOK_INVALID;
                        lexer->cursor = p;
                        return;
                    }
                    lexer->text[out++] = '\'';
                    p += 2;
                    continue;
                }
                ++p;
                break;
            }
            if (out >= SQLITE_EMAIL_MAX) {
                lexer->kind = TOK_INVALID;
                lexer->cursor = p;
                return;
            }
            lexer->text[out++] = *p;
            ++p;
        }
        lexer->text[out] = '\0';
        lexer->length = out;
        lexer->kind = TOK_STRING;
        lexer->cursor = p;
        return;
    }
    default:
        break;
    }

    if (isdigit((unsigned char)*p)) {
        const char *begin = p;
        while (isdigit((unsigned char)*p)) {
            ++p;
        }
        lexer->kind = TOK_NUMBER;
        lexer->start = begin;
        lexer->length = (size_t)(p - begin);
        lexer->cursor = p;
        return;
    }

    if (isalpha((unsigned char)*p) || *p == '_') {
        const char *begin = p;
        while (isalnum((unsigned char)*p) || *p == '_' || *p == '@' ||
               *p == '.' || *p == '-' || *p == '+' || *p == '%') {
            ++p;
        }
        lexer->kind = TOK_WORD;
        lexer->start = begin;
        lexer->length = (size_t)(p - begin);
        lexer->cursor = p;
        return;
    }

    lexer->kind = TOK_INVALID;
    lexer->cursor = p + 1;
}

static int word_is(const Lexer *lexer, const char *keyword)
{
    if (lexer->kind != TOK_WORD) {
        return 0;
    }

    size_t length = strlen(keyword);
    if (lexer->length != length) {
        return 0;
    }

    for (size_t i = 0; i < length; ++i) {
        if (tolower((unsigned char)lexer->start[i]) !=
            tolower((unsigned char)keyword[i])) {
            return 0;
        }
    }

    return 1;
}

static int expect_keyword(Lexer *lexer, const char *keyword)
{
    if (!word_is(lexer, keyword)) {
        return 0;
    }
    lex_next(lexer);
    return 1;
}

static int expect_kind(Lexer *lexer, TokenKind kind)
{
    if (lexer->kind != kind) {
        return 0;
    }
    lex_next(lexer);
    return 1;
}

static int parse_id_token(const Lexer *lexer, int *id)
{
    if (lexer->kind != TOK_NUMBER || lexer->length == 0U ||
        lexer->length > 10U) {
        return 0;
    }

    char buffer[11];
    memcpy(buffer, lexer->start, lexer->length);
    buffer[lexer->length] = '\0';

    char *end = NULL;
    errno = 0;
    long value = strtol(buffer, &end, 10);
    if (errno == ERANGE || end == buffer || *end != '\0' ||
        value <= 0L || value > INT_MAX) {
        return 0;
    }

    *id = (int)value;
    return 1;
}

static int expect_end(Lexer *lexer)
{
    if (lexer->kind == TOK_SEMICOLON) {
        lex_next(lexer);
    }
    return lexer->kind == TOK_END;
}

static int valid_field(const char *value, size_t max_length)
{
    size_t length = strlen(value);
    return length > 0U && length <= max_length;
}

static int parse_insert_values(Lexer *lexer, Statement *statement)
{
    if (!expect_keyword(lexer, "into") || !expect_keyword(lexer, "users") ||
        !expect_keyword(lexer, "values") ||
        !expect_kind(lexer, TOK_LPAREN)) {
        return 0;
    }

    if (!parse_id_token(lexer, &statement->row.id)) {
        return 0;
    }
    lex_next(lexer);

    if (!expect_kind(lexer, TOK_COMMA) || lexer->kind != TOK_STRING) {
        return 0;
    }
    if (!valid_field(lexer->text, SQLITE_USERNAME_MAX)) {
        return 0;
    }
    memcpy(statement->row.username, lexer->text, lexer->length + 1U);
    lex_next(lexer);

    if (!expect_kind(lexer, TOK_COMMA) || lexer->kind != TOK_STRING) {
        return 0;
    }
    if (!valid_field(lexer->text, SQLITE_EMAIL_MAX)) {
        return 0;
    }
    memcpy(statement->row.email, lexer->text, lexer->length + 1U);
    lex_next(lexer);

    if (!expect_kind(lexer, TOK_RPAREN) || !expect_end(lexer)) {
        return 0;
    }

    statement->type = STATEMENT_INSERT;
    return 1;
}

static int lex_bare_field(Lexer *lexer, char *out, size_t max_length)
{
    const char *p = lexer->cursor;
    while (*p != '\0' && isspace((unsigned char)*p)) {
        ++p;
    }

    size_t length = 0;
    while (*p != '\0' && !isspace((unsigned char)*p) && *p != ';') {
        if (length >= max_length) {
            return 0;
        }
        out[length++] = *p;
        ++p;
    }

    if (length == 0U) {
        return 0;
    }

    out[length] = '\0';
    lexer->cursor = p;
    return 1;
}

static int parse_insert_legacy(Lexer *lexer, Statement *statement)
{
    if (!parse_id_token(lexer, &statement->row.id)) {
        return 0;
    }
    lexer->cursor = lexer->start + lexer->length;

    if (!lex_bare_field(lexer, statement->row.username, SQLITE_USERNAME_MAX) ||
        !lex_bare_field(lexer, statement->row.email, SQLITE_EMAIL_MAX)) {
        return 0;
    }

    lex_next(lexer);
    if (!expect_end(lexer)) {
        return 0;
    }

    statement->type = STATEMENT_INSERT;
    return 1;
}

static int parse_insert(Lexer *lexer, Statement *statement)
{
    if (word_is(lexer, "into")) {
        return parse_insert_values(lexer, statement);
    }
    return parse_insert_legacy(lexer, statement);
}

static int parse_select(Lexer *lexer, Statement *statement)
{
    if (!expect_kind(lexer, TOK_STAR) || !expect_keyword(lexer, "from") ||
        !expect_keyword(lexer, "users")) {
        return 0;
    }

    statement->type = STATEMENT_SELECT;
    statement->where_id = 0;

    if (lexer->kind == TOK_END || lexer->kind == TOK_SEMICOLON) {
        return expect_end(lexer);
    }

    if (!expect_keyword(lexer, "where")) {
        return 0;
    }

    if (word_is(lexer, "username") || word_is(lexer, "email")) {
        statement->where_text_field = word_is(lexer, "username") ? 1 : 2;
        lex_next(lexer);
        if (!expect_kind(lexer, TOK_EQUALS) || lexer->kind != TOK_STRING) {
            return 0;
        }
        memcpy(statement->where_text, lexer->text, lexer->length + 1U);
        lex_next(lexer);
        return expect_end(lexer);
    }

    if (!expect_keyword(lexer, "id") ||
        !expect_kind(lexer, TOK_EQUALS)) {
        return 0;
    }

    if (!parse_id_token(lexer, &statement->where_id)) {
        return 0;
    }
    lex_next(lexer);

    return expect_end(lexer);
}

static int parse_update_assignment(Lexer *lexer, Statement *statement)
{
    int is_username = word_is(lexer, "username");
    int is_email = word_is(lexer, "email");
    if (!is_username && !is_email) {
        return 0;
    }

    if ((is_username && statement->update_username) ||
        (is_email && statement->update_email)) {
        return 0;
    }

    lex_next(lexer);
    if (!expect_kind(lexer, TOK_EQUALS) || lexer->kind != TOK_STRING) {
        return 0;
    }

    if (is_username) {
        if (!valid_field(lexer->text, SQLITE_USERNAME_MAX)) {
            return 0;
        }
        memcpy(statement->row.username, lexer->text, lexer->length + 1U);
        statement->update_username = 1;
    } else {
        if (!valid_field(lexer->text, SQLITE_EMAIL_MAX)) {
            return 0;
        }
        memcpy(statement->row.email, lexer->text, lexer->length + 1U);
        statement->update_email = 1;
    }

    lex_next(lexer);
    return 1;
}

static int parse_where_clause(Lexer *lexer, Statement *statement)
{
    if (!expect_keyword(lexer, "where")) {
        return 0;
    }

    if (word_is(lexer, "username") || word_is(lexer, "email")) {
        statement->where_text_field = word_is(lexer, "username") ? 1 : 2;
        lex_next(lexer);
        if (!expect_kind(lexer, TOK_EQUALS) || lexer->kind != TOK_STRING) {
            return 0;
        }
        memcpy(statement->where_text, lexer->text, lexer->length + 1U);
        lex_next(lexer);
        return 1;
    }

    if (!expect_keyword(lexer, "id") || !expect_kind(lexer, TOK_EQUALS)) {
        return 0;
    }

    if (!parse_id_token(lexer, &statement->where_id)) {
        return 0;
    }
    statement->row.id = statement->where_id;
    lex_next(lexer);
    return 1;
}

static int parse_update(Lexer *lexer, Statement *statement)
{
    if (!expect_keyword(lexer, "users") || !expect_keyword(lexer, "set")) {
        return 0;
    }

    if (!parse_update_assignment(lexer, statement)) {
        return 0;
    }

    while (lexer->kind == TOK_COMMA) {
        lex_next(lexer);
        if (!parse_update_assignment(lexer, statement)) {
            return 0;
        }
    }

    if (!parse_where_clause(lexer, statement)) {
        return 0;
    }

    if (!expect_end(lexer)) {
        return 0;
    }

    statement->type = STATEMENT_UPDATE;
    return 1;
}

static int parse_delete(Lexer *lexer, Statement *statement)
{
    if (!expect_keyword(lexer, "from") || !expect_keyword(lexer, "users")) {
        return 0;
    }

    if (!parse_where_clause(lexer, statement)) {
        return 0;
    }

    if (!expect_end(lexer)) {
        return 0;
    }

    statement->type = STATEMENT_DELETE;
    return 1;
}

static int parse_txn_control(Lexer *lexer, Statement *statement, StatementType type)
{
    if (word_is(lexer, "transaction")) {
        lex_next(lexer);
    }

    if (!expect_end(lexer)) {
        return 0;
    }

    statement->type = type;
    return 1;
}

static int parse_savepoint_control(Lexer *lexer, Statement *statement, StatementType type)
{
    const char *name = lexer->start;
    size_t length = lexer->length;
    if (lexer->kind != TOK_WORD || !savepoint_name_valid(name, length)) {
        return 0;
    }
    lex_next(lexer);
    if (!expect_end(lexer)) {
        return 0;
    }

    memcpy(statement->savepoint_name, name, length);
    statement->savepoint_name[length] = '\0';
    statement->type = type;
    return 1;
}

ParserResult parse_statement(const char *input, Statement *statement)
{
    if (input == NULL || statement == NULL) {
        return PARSER_SYNTAX_ERROR;
    }

    memset(statement, 0, sizeof(*statement));

    if (strcmp(input, ".exit") == 0) {
        statement->type = META_EXIT;
        return PARSER_OK;
    }

    if (strcmp(input, ".help") == 0) {
        statement->type = META_HELP;
        return PARSER_OK;
    }

    if (strcmp(input, ".btree") == 0) {
        statement->type = META_BTREE;
        return PARSER_OK;
    }

    Lexer lexer = {0};
    lexer.cursor = input;
    lex_next(&lexer);

    int parsed = 0;
    if (word_is(&lexer, "insert")) {
        lex_next(&lexer);
        parsed = parse_insert(&lexer, statement);
    } else if (word_is(&lexer, "select")) {
        lex_next(&lexer);
        parsed = parse_select(&lexer, statement);
    } else if (word_is(&lexer, "update")) {
        lex_next(&lexer);
        parsed = parse_update(&lexer, statement);
    } else if (word_is(&lexer, "delete")) {
        lex_next(&lexer);
        parsed = parse_delete(&lexer, statement);
    } else if (word_is(&lexer, "begin")) {
        lex_next(&lexer);
        parsed = parse_txn_control(&lexer, statement, STATEMENT_BEGIN);
    } else if (word_is(&lexer, "commit")) {
        lex_next(&lexer);
        parsed = parse_txn_control(&lexer, statement, STATEMENT_COMMIT);
    } else if (expect_keyword(&lexer, "savepoint")) {
        parsed = parse_savepoint_control(&lexer, statement, STATEMENT_SAVEPOINT);
    } else if (expect_keyword(&lexer, "rollback")) {
        if (expect_keyword(&lexer, "to")) {
            parsed = parse_savepoint_control(&lexer, statement, STATEMENT_ROLLBACK_TO);
        } else {
            parsed = parse_txn_control(&lexer, statement, STATEMENT_ROLLBACK);
        }
    } else if (expect_keyword(&lexer, "release")) {
        parsed = parse_savepoint_control(&lexer, statement, STATEMENT_RELEASE);
    }

    return parsed ? PARSER_OK : PARSER_SYNTAX_ERROR;
}

const char *parser_result_string(ParserResult result)
{
    switch (result) {
    case PARSER_OK:
        return "ok";
    case PARSER_SYNTAX_ERROR:
        return "syntax error";
    default:
        return "unknown parser error";
    }
}

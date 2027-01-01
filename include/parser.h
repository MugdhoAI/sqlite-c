#ifndef PARSER_H
#define PARSER_H

#include "sqlite.h"

typedef enum {
    STATEMENT_INSERT,
    STATEMENT_SELECT,
    STATEMENT_UPDATE,
    STATEMENT_DELETE,
    STATEMENT_BEGIN,
    STATEMENT_COMMIT,
    STATEMENT_ROLLBACK,
    META_EXIT,
    META_HELP,
    META_BTREE,
    STATEMENT_SAVEPOINT,
    STATEMENT_ROLLBACK_TO,
    STATEMENT_RELEASE
} StatementType;

typedef enum {
    PARSER_OK = 0,
    PARSER_SYNTAX_ERROR
} ParserResult;

typedef struct {
    StatementType type;
    Row row;
    int where_id;
    int where_text_field;
    char where_text[SQLITE_EMAIL_MAX + 1];
    int update_username;
    int update_email;
    char savepoint_name[SQLITE_SAVEPOINT_NAME_MAX + 1U];
} Statement;

ParserResult parse_statement(const char *input, Statement *statement);
const char *parser_result_string(ParserResult result);

#endif

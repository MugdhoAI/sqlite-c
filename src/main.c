#include "build_paths.h"
#include "parser.h"
#include "sqlite.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef DATABASE_FILE
#define DATABASE_FILE SQLITE_C_BUILD_PATH("sqlite.db")
#endif

/* The longest savepoint command must fit, including the line ending and NUL.
 * Otherwise the shell can create a mark that it cannot roll back to. */
#define SAVEPOINT_INPUT_SIZE (sizeof("ROLLBACK TO ;\n") + SQLITE_SAVEPOINT_NAME_MAX)
#ifndef SQLITE_SHELL_INPUT_SIZE
#define DEFAULT_INPUT_SIZE 512U
#define SQLITE_SHELL_INPUT_SIZE \
    (SAVEPOINT_INPUT_SIZE > DEFAULT_INPUT_SIZE ? SAVEPOINT_INPUT_SIZE : DEFAULT_INPUT_SIZE)
#endif

_Static_assert(SQLITE_SHELL_INPUT_SIZE >= SAVEPOINT_INPUT_SIZE,
               "increase SQLITE_SHELL_INPUT_SIZE to fit ROLLBACK TO with a maximum-length name");
#define COMMAND_MAX_BYTES (SQLITE_SHELL_INPUT_SIZE - 2U)

static void print_prompt(void)
{
    printf("db > ");
    fflush(stdout);
}

static void print_help(void)
{
    puts(".help");
    puts(".exit");
    puts(".btree");
    puts("INSERT INTO users VALUES (id, 'username', 'email');");
    puts("SELECT * FROM users;");
    puts("UPDATE users SET username = 'name' WHERE id = 1;");
    puts("DELETE FROM users WHERE id = 1;");
    puts("BEGIN;");
    puts("SAVEPOINT <name>;");
    puts("ROLLBACK TO <name>;");
    puts("RELEASE <name>;");
    puts("COMMIT;");
    puts("ROLLBACK;");
    printf("Maximum savepoint name length %zu bytes\n", (size_t)SQLITE_SAVEPOINT_NAME_MAX);
    printf("Maximum command length %zu bytes\n", (size_t)COMMAND_MAX_BYTES);
}

static void report_error(SqliteResult result)
{
    if (result != SQLITE_OK) {
        printf("error: %s\n", sqlite_result_string(result));
    }
}

static void print_rows(const Table *table, const Statement *statement)
{
    TableCursor *cursor = table_scan_begin(table);
    if (cursor == NULL) {
        report_error(SQLITE_IO_ERROR);
        return;
    }

    Row row;
    SqliteResult result;
    while ((result = table_scan_next(cursor, &row)) == SQLITE_OK) {
        const char *value = statement->where_text_field == 1 ? row.username : row.email;
        if (!statement->where_text_field || strcmp(value, statement->where_text) == 0) {
            printf("%d | %s | %s\n", row.id, row.username, row.email);
        }
    }
    table_scan_close(cursor);
    if (result != SQLITE_ROW_NOT_FOUND) {
        report_error(result);
    }
}

int main(void)
{
    SqliteResult open_result;
    const char *path = getenv("SQLITE_C_DATABASE");
    Table *table = table_open(path && *path ? path : DATABASE_FILE, &open_result);
    if (table == NULL) {
        fprintf(stderr, "failed to open database: %s\n",
                sqlite_result_string(open_result));
        return 1;
    }

    char input[SQLITE_SHELL_INPUT_SIZE];
    int status = 0;

    for (;;) {
        print_prompt();

        /* Consume exactly one line, even if it contains a NUL or is too long.
         * Keep room for the newline and terminator as in the original shell. */
        size_t length = 0;
        int overflow = 0;
        int ch;
        while ((ch = getchar()) != '\n' && ch != EOF) {
            if (length < sizeof(input) - 1U) {
                input[length++] = (char)ch;
            } else {
                overflow = 1;
            }
        }
        if (ch == EOF && ferror(stdin)) {
            fputs("failed to read command\n", stderr);
            status = 1;
            break;
        }
        if (ch == EOF && length == 0U) {
            putchar('\n');
            break;
        }

        if (ch == '\n' && length > 0U && input[length - 1U] == '\r') {
            --length;
        }
        if (overflow || length > COMMAND_MAX_BYTES) {
            puts("command too long");
            continue;
        }
        if (memchr(input, '\0', length) != NULL) {
            puts(parser_result_string(PARSER_SYNTAX_ERROR));
            continue;
        }
        input[length] = '\0';

        Statement statement;
        ParserResult parse_result = parse_statement(input, &statement);

        if (parse_result != PARSER_OK) {
            puts(parser_result_string(parse_result));
            continue;
        }

        switch (statement.type) {
        case META_EXIT:
            goto done;
        case META_HELP:
            print_help();
            break;
        case META_BTREE:
            table_print_tree(table);
            break;
        case STATEMENT_SELECT:
            if (statement.where_id > 0) {
                Row row;
                SqliteResult result = table_find(table, statement.where_id, &row);
                if (result == SQLITE_OK) {
                    printf("%d | %s | %s\n", row.id, row.username, row.email);
                } else {
                    report_error(result);
                }
            } else {
                print_rows(table, &statement);
            }
            break;
        case STATEMENT_INSERT:
            report_error(table_insert(table, &statement.row));
            break;
        case STATEMENT_UPDATE: {
            SqliteResult result;
            if (statement.where_text_field > 0) {
                result = table_update_where_text(
                    table, &statement.row, statement.update_username,
                    statement.update_email, statement.where_text_field,
                    statement.where_text);
            } else {
                result = table_update(table, &statement.row, statement.update_username,
                                      statement.update_email);
            }
            report_error(result);
            break;
        }
        case STATEMENT_DELETE: {
            SqliteResult result;
            if (statement.where_text_field > 0) {
                result = table_delete_where_text(table, statement.where_text_field,
                                                 statement.where_text);
            } else {
                result = table_delete(table, statement.where_id);
            }
            report_error(result);
            break;
        }
        case STATEMENT_BEGIN:
            report_error(table_begin(table));
            break;
        case STATEMENT_COMMIT:
            report_error(table_commit(table));
            break;
        case STATEMENT_ROLLBACK:
            report_error(table_rollback(table));
            break;
        case STATEMENT_SAVEPOINT:
            report_error(table_savepoint(table, statement.savepoint_name));
            break;
        case STATEMENT_ROLLBACK_TO:
            report_error(table_rollback_to(table, statement.savepoint_name));
            break;
        case STATEMENT_RELEASE:
            report_error(table_release(table, statement.savepoint_name));
            break;
        }
    }

done:
    if (table_close(table) != SQLITE_OK) {
        fputs("failed to flush database\n", stderr);
        return 1;
    }

    return status;
}

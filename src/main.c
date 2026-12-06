#include "parser.h"
#include "sqlite.h"

#include <stdio.h>
#include <string.h>

#define DATABASE_FILE "build/sqlite.db"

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
    puts("COMMIT;");
    puts("ROLLBACK;");
}

static void print_rows(const Table *table)
{
    TableCursor *cursor = table_scan_begin(table);
    if (cursor == NULL) {
        return;
    }

    Row row;
    while (table_scan_next(cursor, &row) == SQLITE_OK) {
        printf("%d | %s | %s\n", row.id, row.username, row.email);
    }

    table_scan_close(cursor);
}

static void print_filtered_rows(Table *table, const Statement *statement)
{
    TableCursor *cursor = table_scan_begin(table);
    if (cursor == NULL) {
        return;
    }

    Row row;
    while (table_scan_next(cursor, &row) == SQLITE_OK) {
        const char *value = statement->where_text_field == 1 ? row.username : row.email;
        if (strcmp(value, statement->where_text) == 0) {
            printf("%d | %s | %s\n", row.id, row.username, row.email);
        }
    }

    table_scan_close(cursor);
}

int main(void)
{
    SqliteResult open_result;
    Table *table = table_open(DATABASE_FILE, &open_result);
    if (table == NULL) {
        fprintf(stderr, "failed to open database: %s\n",
                sqlite_result_string(open_result));
        return 1;
    }

    char input[512];

    for (;;) {
        print_prompt();

        if (fgets(input, sizeof(input), stdin) == NULL) {
            putchar('\n');
            break;
        }

        if (strchr(input, '\n') == NULL && !feof(stdin)) {
            int ch;
            while ((ch = getchar()) != '\n' && ch != EOF) {
            }
            puts("command too long");
            continue;
        }

        input[strcspn(input, "\n")] = '\0';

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
                    printf("error: %s\n", sqlite_result_string(result));
                }
            } else if (statement.where_text_field > 0) {
                print_filtered_rows(table, &statement);
            } else {
                print_rows(table);
            }
            break;
        case STATEMENT_INSERT: {
            SqliteResult result = table_insert(table, &statement.row);
            if (result != SQLITE_OK) {
                printf("error: %s\n", sqlite_result_string(result));
            }
            break;
        }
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
            if (result != SQLITE_OK) {
                printf("error: %s\n", sqlite_result_string(result));
            }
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
            if (result != SQLITE_OK) {
                printf("error: %s\n", sqlite_result_string(result));
            }
            break;
        }
        case STATEMENT_BEGIN: {
            SqliteResult result = table_begin(table);
            if (result != SQLITE_OK) {
                printf("error: %s\n", sqlite_result_string(result));
            }
            break;
        }
        case STATEMENT_COMMIT: {
            SqliteResult result = table_commit(table);
            if (result != SQLITE_OK) {
                printf("error: %s\n", sqlite_result_string(result));
            }
            break;
        }
        case STATEMENT_ROLLBACK: {
            SqliteResult result = table_rollback(table);
            if (result != SQLITE_OK) {
                printf("error: %s\n", sqlite_result_string(result));
            }
            break;
        }
        }
    }

done:
    if (table_close(table) != SQLITE_OK) {
        fputs("failed to flush database\n", stderr);
        return 1;
    }

    return 0;
}

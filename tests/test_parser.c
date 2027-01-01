#include "parser.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void test_insert(void)
{
    Statement statement;
    assert(parse_statement(
        "INSERT INTO users VALUES (7, 'alice', 'alice@example.com');",
        &statement) == PARSER_OK);
    assert(statement.type == STATEMENT_INSERT);
    assert(statement.row.id == 7);
    assert(strcmp(statement.row.username, "alice") == 0);
    assert(strcmp(statement.row.email, "alice@example.com") == 0);
}

static void test_insert_rejects_trailing_input(void)
{
    Statement statement;
    assert(parse_statement(
        "INSERT INTO users VALUES (7, 'alice', 'alice@example.com'); garbage",
        &statement) == PARSER_SYNTAX_ERROR);
}

static void test_select(void)
{
    Statement statement;
    assert(parse_statement("SELECT * FROM users;", &statement) == PARSER_OK);
    assert(statement.type == STATEMENT_SELECT);
}

static void test_select_by_id(void)
{
    Statement statement;
    assert(parse_statement("SELECT * FROM users WHERE id = 42;", &statement) == PARSER_OK);
    assert(statement.type == STATEMENT_SELECT);
    assert(statement.where_id == 42);
}

static void test_select_rejects_trailing_input(void)
{
    Statement statement;
    assert(parse_statement("SELECT * FROM users WHERE id = 42 garbage", &statement) ==
           PARSER_SYNTAX_ERROR);
    assert(parse_statement("SELECT * FROM users WHERE id = 42abc", &statement) ==
           PARSER_SYNTAX_ERROR);
}

static void test_select_allows_trailing_whitespace(void)
{
    Statement statement;
    assert(parse_statement("SELECT * FROM users;   ", &statement) == PARSER_OK);
}

static void test_meta_command(void)
{
    Statement statement;
    assert(parse_statement(".btree", &statement) == PARSER_OK);
    assert(statement.type == META_BTREE);
}

static void test_numeric_overflow_is_rejected(void)
{
    Statement statement;
    assert(parse_statement(
        "INSERT INTO users VALUES (2147483648, 'alice', 'alice@example.com');",
        &statement) == PARSER_SYNTAX_ERROR);
    assert(parse_statement("SELECT * FROM users WHERE id = 999999999999999999999;",
                           &statement) == PARSER_SYNTAX_ERROR);
}

static void test_invalid_input(void)
{
    Statement statement;
    assert(parse_statement("SELECT username FROM users;", &statement) ==
           PARSER_SYNTAX_ERROR);
}

static void test_lowercase_insert_and_select(void)
{
    Statement statement;
    assert(parse_statement(
               "insert into users values (8, 'carol', 'carol@example.com');",
               &statement) == PARSER_OK);
    assert(statement.type == STATEMENT_INSERT);
    assert(statement.row.id == 8);
    assert(strcmp(statement.row.username, "carol") == 0);
    assert(strcmp(statement.row.email, "carol@example.com") == 0);

    assert(parse_statement("select * from users;", &statement) == PARSER_OK);
    assert(statement.type == STATEMENT_SELECT);
    assert(parse_statement("select * from users where id = 9;", &statement) ==
           PARSER_OK);
    assert(statement.where_id == 9);
}

static void test_legacy_insert(void)
{
    Statement statement;
    assert(parse_statement("insert 5 bob bob@example.com", &statement) ==
           PARSER_OK);
    assert(statement.type == STATEMENT_INSERT);
    assert(statement.row.id == 5);
    assert(strcmp(statement.row.username, "bob") == 0);
    assert(strcmp(statement.row.email, "bob@example.com") == 0);
}

static void test_legacy_insert_semicolon_is_not_part_of_email(void)
{
    Statement statement;
    assert(parse_statement("insert 5 bob bob@example.com;", &statement) ==
           PARSER_OK);
    assert(statement.type == STATEMENT_INSERT);
    assert(strcmp(statement.row.email, "bob@example.com") == 0);

    assert(parse_statement("insert 5 bob bob@example.com; garbage",
                           &statement) == PARSER_SYNTAX_ERROR);
    assert(parse_statement("insert 5 bob bob@example.com garbage",
                           &statement) == PARSER_SYNTAX_ERROR);
}

static void test_meta_help_and_exit(void)
{
    Statement statement;
    assert(parse_statement(".help", &statement) == PARSER_OK);
    assert(statement.type == META_HELP);
    assert(parse_statement(".exit", &statement) == PARSER_OK);
    assert(statement.type == META_EXIT);
}

static void test_parse_rejects_null_and_empty(void)
{
    Statement statement;
    assert(parse_statement(NULL, &statement) == PARSER_SYNTAX_ERROR);
    assert(parse_statement("SELECT * FROM users;", NULL) ==
           PARSER_SYNTAX_ERROR);
    assert(parse_statement("", &statement) == PARSER_SYNTAX_ERROR);
}

static void test_parse_rejects_zero_id(void)
{
    Statement statement;
    assert(parse_statement(
               "INSERT INTO users VALUES (0, 'alice', 'alice@example.com');",
               &statement) == PARSER_SYNTAX_ERROR);
    assert(parse_statement("SELECT * FROM users WHERE id = 0;", &statement) ==
           PARSER_SYNTAX_ERROR);
    assert(parse_statement("SELECT * FROM users WHERE id = -1;", &statement) ==
           PARSER_SYNTAX_ERROR);
}

static void test_insert_rejects_empty_fields(void)
{
    Statement statement;
    assert(parse_statement("INSERT INTO users VALUES (1, '', 'a@b.com');",
                           &statement) == PARSER_SYNTAX_ERROR);
    assert(parse_statement("INSERT INTO users VALUES (1, 'alice', '');",
                           &statement) == PARSER_SYNTAX_ERROR);
    assert(parse_statement("INSERT INTO users VALUES (1, alice, 'a@b.com');",
                           &statement) == PARSER_SYNTAX_ERROR);
}

static void test_insert_field_length_limits(void)
{
    Statement statement;
    char username[SQLITE_USERNAME_MAX + 2U];
    char email[SQLITE_EMAIL_MAX + 2U];
    char input[sizeof("INSERT INTO users VALUES (1, 'alice', 'a@b.com');") +
               sizeof(username) + sizeof(email)];

    memset(username, 'a', SQLITE_USERNAME_MAX);
    username[SQLITE_USERNAME_MAX] = '\0';
    snprintf(input, sizeof(input),
             "INSERT INTO users VALUES (1, '%s', 'a@b.com');", username);
    assert(parse_statement(input, &statement) == PARSER_OK);
    assert(strlen(statement.row.username) == SQLITE_USERNAME_MAX);

    username[SQLITE_USERNAME_MAX] = 'a';
    username[SQLITE_USERNAME_MAX + 1U] = '\0';
    snprintf(input, sizeof(input),
             "INSERT INTO users VALUES (1, '%s', 'a@b.com');", username);
    assert(parse_statement(input, &statement) == PARSER_SYNTAX_ERROR);

    memset(email, 'e', SQLITE_EMAIL_MAX);
    email[SQLITE_EMAIL_MAX] = '\0';
    snprintf(input, sizeof(input),
             "INSERT INTO users VALUES (1, 'alice', '%s');", email);
    assert(parse_statement(input, &statement) == PARSER_OK);
    assert(strlen(statement.row.email) == SQLITE_EMAIL_MAX);

    email[SQLITE_EMAIL_MAX] = 'e';
    email[SQLITE_EMAIL_MAX + 1U] = '\0';
    snprintf(input, sizeof(input),
             "INSERT INTO users VALUES (1, 'alice', '%s');", email);
    assert(parse_statement(input, &statement) == PARSER_SYNTAX_ERROR);
}

static void test_characterization_spacing_and_suffixes(void)
{
    Statement statement;
    assert(parse_statement("INSERT INTO users VALUES(7,'alice','alice@example.com')",
                           &statement) == PARSER_OK);
    assert(statement.row.id == 7);
    assert(parse_statement("INSERT INTO users VALUES (7, 'alice', 'alice@example.com')",
                           &statement) == PARSER_OK);
    assert(parse_statement("SELECT * FROM users WHERE id=42", &statement) == PARSER_OK);
    assert(statement.where_id == 42);
    assert(parse_statement("SELECT * FROM users WHERE id = 0042;", &statement) == PARSER_OK);
    assert(statement.where_id == 42);
    assert(parse_statement("INSERT INTO users VALUES (3, 'alice smith', 'a@b.com');",
                           &statement) == PARSER_OK);
    assert(strcmp(statement.row.username, "alice smith") == 0);
}

static void test_characterization_rejections_hold(void)
{
    Statement statement;
    assert(parse_statement(".exit ", &statement) == PARSER_SYNTAX_ERROR);
    assert(parse_statement(" ", &statement) == PARSER_SYNTAX_ERROR);
    assert(parse_statement("INSERT INTO users VALUES (1, 'alice');",
                           &statement) == PARSER_SYNTAX_ERROR);
    assert(parse_statement("INSERT INTO users VALUES (1, 'alice', 'a@b.com', 'extra');",
                           &statement) == PARSER_SYNTAX_ERROR);
}

static void test_new_parser_case_and_whitespace_freedom(void)
{
    Statement statement;
    assert(parse_statement("Insert Into Users Values (11, 'dave', 'dave@example.com');",
                           &statement) == PARSER_OK);
    assert(statement.row.id == 11);
    assert(parse_statement("SeLeCt * FrOm UsErS WhErE Id = 12;", &statement) == PARSER_OK);
    assert(statement.where_id == 12);
    assert(parse_statement("SELECT\t*\tFROM\tusers;", &statement) == PARSER_OK);
    assert(parse_statement("INSERT INTO users VALUES (7, 'alice', 'alice@example.com' )",
                           &statement) == PARSER_OK);
    assert(parse_statement("INSERT 5 bob bob@example.com", &statement) == PARSER_OK);
    assert(statement.row.id == 5);
    assert(strcmp(statement.row.email, "bob@example.com") == 0);
}

static void test_new_parser_string_escapes(void)
{
    Statement statement;
    assert(parse_statement("INSERT INTO users VALUES (13, 'o''brien', 'ob@example.com');",
                           &statement) == PARSER_OK);
    assert(strcmp(statement.row.username, "o'brien") == 0);
    assert(parse_statement("INSERT INTO users VALUES (13, 'unterminated, 'a@b.com');",
                           &statement) == PARSER_SYNTAX_ERROR);
    assert(parse_statement("INSERT INTO users VALUES (13, 'al'ice', 'a@b.com');",
                           &statement) == PARSER_SYNTAX_ERROR);
}

static void test_update_grammar(void)
{
    Statement statement;
    assert(parse_statement("UPDATE users SET username = 'alice2' WHERE id = 7;",
                           &statement) == PARSER_OK);
    assert(statement.type == STATEMENT_UPDATE);
    assert(statement.row.id == 7);
    assert(statement.update_username == 1);
    assert(statement.update_email == 0);
    assert(strcmp(statement.row.username, "alice2") == 0);

    assert(parse_statement("update users set email = 'new@example.com', username = 'bob' where id = 3",
                           &statement) == PARSER_OK);
    assert(statement.update_username == 1);
    assert(statement.update_email == 1);
    assert(strcmp(statement.row.email, "new@example.com") == 0);
    assert(strcmp(statement.row.username, "bob") == 0);
    assert(statement.row.id == 3);
}

static void test_update_rejections(void)
{
    Statement statement;
    assert(parse_statement("UPDATE users SET id = 9 WHERE id = 1;",
                           &statement) == PARSER_SYNTAX_ERROR);
    assert(parse_statement("UPDATE users SET username = 'a', username = 'b' WHERE id = 1;",
                           &statement) == PARSER_SYNTAX_ERROR);
    assert(parse_statement("UPDATE users SET age = '3' WHERE id = 1;",
                           &statement) == PARSER_SYNTAX_ERROR);
    assert(parse_statement("UPDATE users SET username = 'a';",
                           &statement) == PARSER_SYNTAX_ERROR);
    assert(parse_statement("UPDATE users WHERE id = 1;",
                           &statement) == PARSER_SYNTAX_ERROR);
    assert(parse_statement("UPDATE users SET username = 5 WHERE id = 1;",
                           &statement) == PARSER_SYNTAX_ERROR);
    assert(parse_statement("UPDATE users SET username = '' WHERE id = 1;",
                           &statement) == PARSER_SYNTAX_ERROR);
    assert(parse_statement("UPDATE users SET username = 'a' WHERE id = 0;",
                           &statement) == PARSER_SYNTAX_ERROR);
}

static void test_delete_grammar(void)
{
    Statement statement;
    assert(parse_statement("DELETE FROM users WHERE id = 7;", &statement) == PARSER_OK);
    assert(statement.type == STATEMENT_DELETE);
    assert(statement.where_id == 7);

    assert(parse_statement("delete from users where id = 3", &statement) == PARSER_OK);
    assert(statement.where_id == 3);
}

static void test_delete_rejections(void)
{
    Statement statement;
    assert(parse_statement("DELETE FROM users;", &statement) == PARSER_SYNTAX_ERROR);
    assert(parse_statement("DELETE FROM users WHERE age = 1;",
                           &statement) == PARSER_SYNTAX_ERROR);
    assert(parse_statement("DELETE users WHERE id = 1;", &statement) == PARSER_SYNTAX_ERROR);
    assert(parse_statement("DELETE FROM users WHERE id = 0;",
                           &statement) == PARSER_SYNTAX_ERROR);
    assert(parse_statement("DELETE FROM users WHERE id = 'a';",
                           &statement) == PARSER_SYNTAX_ERROR);
}

static void test_select_text_predicates(void)
{
    Statement statement;
    assert(parse_statement("SELECT * FROM users WHERE username = 'alice';",
                           &statement) == PARSER_OK);
    assert(statement.type == STATEMENT_SELECT);
    assert(statement.where_text_field == 1);
    assert(strcmp(statement.where_text, "alice") == 0);
    assert(statement.where_id == 0);

    assert(parse_statement("select * from users where email = 'a@b.com'",
                           &statement) == PARSER_OK);
    assert(statement.where_text_field == 2);
    assert(strcmp(statement.where_text, "a@b.com") == 0);

    assert(parse_statement("SELECT * FROM users WHERE age = '3';",
                           &statement) == PARSER_SYNTAX_ERROR);
    assert(parse_statement("SELECT * FROM users WHERE username = 5;",
                           &statement) == PARSER_SYNTAX_ERROR);
    assert(parse_statement("SELECT * FROM users WHERE id = 'a';",
                           &statement) == PARSER_SYNTAX_ERROR);
}

static void test_transaction_control_grammar(void)
{
    Statement statement;
    assert(parse_statement("BEGIN;", &statement) == PARSER_OK);
    assert(statement.type == STATEMENT_BEGIN);
    assert(parse_statement("begin transaction;", &statement) == PARSER_OK);
    assert(statement.type == STATEMENT_BEGIN);
    assert(parse_statement("COMMIT;", &statement) == PARSER_OK);
    assert(statement.type == STATEMENT_COMMIT);
    assert(parse_statement("commit transaction", &statement) == PARSER_OK);
    assert(statement.type == STATEMENT_COMMIT);
    assert(parse_statement("ROLLBACK;", &statement) == PARSER_OK);
    assert(statement.type == STATEMENT_ROLLBACK);
    assert(parse_statement("rollback transaction;", &statement) == PARSER_OK);
    assert(statement.type == STATEMENT_ROLLBACK);
}

static void test_transaction_control_rejections(void)
{
    Statement statement;
    assert(parse_statement("BEGIN users;", &statement) == PARSER_SYNTAX_ERROR);
    assert(parse_statement("COMMIT now;", &statement) == PARSER_SYNTAX_ERROR);
    assert(parse_statement("ROLLBACK TO;", &statement) == PARSER_SYNTAX_ERROR);
    assert(parse_statement("ROLLBACK target;", &statement) == PARSER_SYNTAX_ERROR);
    assert(parse_statement("ROLLBACK TRANSACTION TO target;", &statement) ==
           PARSER_SYNTAX_ERROR);
    assert(parse_statement("ROLLBACK TOX target;", &statement) == PARSER_SYNTAX_ERROR);
}

static void assert_named_command(const char *input, StatementType type, const char *name)
{
    Statement statement;
    ParserResult result = parse_statement(input, &statement);
    if (strlen(name) > SQLITE_SAVEPOINT_NAME_MAX) {
        assert(result == PARSER_SYNTAX_ERROR);
        return;
    }
    assert(result == PARSER_OK);
    assert(statement.type == type);
    assert(strcmp(statement.savepoint_name, name) == 0);
}

static void test_savepoint_grammar(void)
{
    Statement statement;
    char input[] = " \tsAvEpOiNt  D ;  ";
    assert(parse_statement(input, &statement) == PARSER_OK);
    memset(input, 0, sizeof(input));
    assert(statement.type == STATEMENT_SAVEPOINT);
    assert(strcmp(statement.savepoint_name, "D") == 0);

    assert_named_command("SAVEPOINT Draft_1", STATEMENT_SAVEPOINT, "Draft_1");
    assert_named_command("ROLLBACK TO savepoint;", STATEMENT_ROLLBACK_TO, "savepoint");
    assert_named_command("rOlLbAcK\tTo   _v2  ", STATEMENT_ROLLBACK_TO, "_v2");
    assert_named_command("rElEaSe\tA", STATEMENT_RELEASE, "A");

    assert(parse_statement("rollback transaction", &statement) == PARSER_OK);
    assert(statement.type == STATEMENT_ROLLBACK);
    assert(statement.savepoint_name[0] == '\0');
}

static const struct {
    const char *command;
    StatementType type;
} savepoint_commands[] = {
    {"SAVEPOINT", STATEMENT_SAVEPOINT},
    {"ROLLBACK TO", STATEMENT_ROLLBACK_TO},
    {"RELEASE", STATEMENT_RELEASE}
};

static ParserResult parse_with_argument(const char *command, const char *argument,
                                        Statement *statement)
{
    size_t size = strlen(command) + sizeof(" ") + strlen(argument);
    char *input = malloc(size);
    assert(input != NULL);
    int written = snprintf(input, size, "%s %s", command, argument);
    assert(written > 0 && (size_t)written == size - 1U);
    ParserResult result = parse_statement(input, statement);
    free(input);
    return result;
}

static void test_savepoint_name_limits(void)
{
    Statement statement;
    char name[SQLITE_SAVEPOINT_NAME_MAX + 2U];
    for (size_t i = 0; i < sizeof(savepoint_commands) / sizeof(savepoint_commands[0]); ++i) {
        const char *command = savepoint_commands[i].command;
        for (size_t length = 1U; length <= SQLITE_SAVEPOINT_NAME_MAX + 1U; ++length) {
            memset(name, 'a', length);
            name[0] = '_';
            name[length] = '\0';
            ParserResult result = parse_with_argument(command, name, &statement);
            if (length > SQLITE_SAVEPOINT_NAME_MAX) {
                assert(result == PARSER_SYNTAX_ERROR);
            } else {
                assert(result == PARSER_OK);
                assert(statement.type == savepoint_commands[i].type);
                assert(strcmp(statement.savepoint_name, name) == 0);
            }
        }
    }
}

static void test_savepoint_rejections(void)
{
    const char *invalid[] = {
        "", ";", "123", "1name", "'name'", "\"name\"", "a.b", "a@b", "a-b",
        "a+b", "a%b", "a/b", "a\xC3\xA9", "a;;", "a b", "a; COMMIT;", "a, b"
    };
    Statement statement;
    for (size_t i = 0; i < sizeof(savepoint_commands) / sizeof(savepoint_commands[0]); ++i) {
        const char *command = savepoint_commands[i].command;
        for (size_t j = 0; j < sizeof(invalid) / sizeof(invalid[0]); ++j) {
            assert(parse_with_argument(command, invalid[j], &statement) == PARSER_SYNTAX_ERROR);
        }
    }

    /* Name restrictions must not affect legacy bare fields. */
    assert(parse_statement("insert 5 bob-test bob+tag@example.com;", &statement) == PARSER_OK);
    assert(statement.type == STATEMENT_INSERT);
    assert(strcmp(statement.row.username, "bob-test") == 0);
    assert(strcmp(statement.row.email, "bob+tag@example.com") == 0);
}

static void test_write_text_predicates(void)
{
    Statement statement;
    assert(parse_statement("DELETE FROM users WHERE username = 'alice';",
                           &statement) == PARSER_OK);
    assert(statement.type == STATEMENT_DELETE);
    assert(statement.where_text_field == 1);
    assert(strcmp(statement.where_text, "alice") == 0);

    assert(parse_statement("DELETE FROM users WHERE email = 'a@example.com';",
                           &statement) == PARSER_OK);
    assert(statement.where_text_field == 2);
    assert(strcmp(statement.where_text, "a@example.com") == 0);

    assert(parse_statement("UPDATE users SET email = 'new@example.com' WHERE username = 'alice';",
                           &statement) == PARSER_OK);
    assert(statement.type == STATEMENT_UPDATE);
    assert(statement.where_text_field == 1);
    assert(strcmp(statement.where_text, "alice") == 0);
    assert(statement.update_email == 1);
    assert(strcmp(statement.row.email, "new@example.com") == 0);

    assert(parse_statement("UPDATE users SET username = 'al' WHERE email = 'a@example.com';",
                           &statement) == PARSER_OK);
    assert(statement.where_text_field == 2);
    assert(statement.update_username == 1);
}

int main(void)
{
    test_insert();
    test_insert_rejects_trailing_input();
    test_select();
    test_select_by_id();
    test_select_rejects_trailing_input();
    test_select_allows_trailing_whitespace();
    test_meta_command();
    test_invalid_input();
    test_numeric_overflow_is_rejected();
    test_lowercase_insert_and_select();
    test_legacy_insert();
    test_legacy_insert_semicolon_is_not_part_of_email();
    test_meta_help_and_exit();
    test_parse_rejects_null_and_empty();
    test_parse_rejects_zero_id();
    test_insert_rejects_empty_fields();
    test_insert_field_length_limits();
    test_characterization_spacing_and_suffixes();
    test_characterization_rejections_hold();
    test_new_parser_case_and_whitespace_freedom();
    test_new_parser_string_escapes();
    test_update_grammar();
    test_update_rejections();
    test_delete_grammar();
    test_delete_rejections();
    test_select_text_predicates();
    test_transaction_control_grammar();
    test_transaction_control_rejections();
    test_savepoint_grammar();
    test_savepoint_name_limits();
    test_savepoint_rejections();
    test_write_text_predicates();
    return 0;
}

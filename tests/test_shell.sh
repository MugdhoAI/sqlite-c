#!/bin/sh
set -eu

shell=${1:-./build/sqlite-c}
case "$shell" in
    /*) ;;
    *) shell="$PWD/$shell" ;;
esac
[ -x "$shell" ] || { echo "Cannot execute $shell" >&2; exit 1; }

# Override even an absolute compiled path or an inherited database setting.
work=$(mktemp -d)
work=$(cd "$work" && pwd -P)
db_dir="$work/data"
export SQLITE_C_DATABASE="$db_dir/test.db"
shell_pid=
cleanup() {
    if [ -n "$shell_pid" ]; then
        kill -9 "$shell_pid" 2>/dev/null || true
        wait "$shell_pid" 2>/dev/null || true
    fi
    rm -f "$db_dir"/* "$work/txn_fifo" "$work/txn.out"
    rmdir "$db_dir" "$work"
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM
cd "$work"
mkdir "$db_dir"

limit=$(printf '.help\n.exit\n' | "$shell" | sed -n 's/^Maximum command length \([0-9][0-9]*\) bytes$/\1/p')
[ "$limit" -gt 0 ] || { echo "missing shell input limit" >&2; exit 1; }
output=$(
    {
        printf "INSERT INTO users VALUES (1, 'alice', 'alice@example.com');"
        printf '%*s' "$limit" ''
        printf '\nSELECT * FROM users;\n.exit\n'
    } | "$shell"
)

printf '%s\n' "$output" | grep -q "command too long"
if printf '%s\n' "$output" | grep -q "1 | alice | alice@example.com"; then
    echo "oversized command was partially executed" >&2
    exit 1
fi

# Only the shell's database should exist after a clean exit.
set -- "$db_dir"/*
[ "$#" -eq 1 ] && [ -f "$1" ] || { echo "unexpected database files" >&2; exit 1; }
database=$1
[ "$database" = "$SQLITE_C_DATABASE" ] || { echo "unexpected database path" >&2; exit 1; }
prompt='db > '

# A successful shell exit can still include syntax or execution errors.
# Strip prompts only, then compare the entire response, including stderr.
shell_output() {
    raw=$("$shell" 2>&1) || { printf '%s\n' "$raw" >&2; return 1; }
    [ -n "$raw" ] || { echo "shell produced no prompts" >&2; return 1; }
    printf '%s\n' "$raw" | sed "s/^\($prompt\)*//"
}

expect_output() {
    actual=$(shell_output) || return 1
    if [ "$actual" != "$1" ]; then
        printf 'expected <%s>, received <%s>\n' "$1" "$actual" >&2
        return 1
    fi
}

help=$(printf '.help\n.exit\n' | shell_output)
for form in 'SAVEPOINT <name>;' 'ROLLBACK TO <name>;' 'RELEASE <name>;'; do
    printf '%s\n' "$help" | grep -Fxq "$form"
done

name_limit=$(printf '%s\n' "$help" | sed -n 's/^Maximum savepoint name length \([0-9][0-9]*\) bytes$/\1/p')
[ "$name_limit" -gt 0 ] || { echo "missing savepoint name limit" >&2; exit 1; }
draft=draft
if [ "${#draft}" -gt "$name_limit" ]; then draft=d; fi

# Both rollback commands are the same length. Replace the optional semicolon
# with one more name byte to exercise the parser even at the command limit.
longest=$(printf '%*s' "$name_limit" '' | tr ' ' 'Z')
expect_output 'syntax error
1 | pending | pending@example.com' <<SQL
BEGIN;
SAVEPOINT $longest;
insert 1 pending pending@example.com
ROLLBACK TO ${longest}x
SELECT * FROM users;
ROLLBACK TO $longest;
RELEASE $longest;
SELECT * FROM users;
ROLLBACK;
.exit
SQL

# A CRLF terminator must not consume an extra byte of command capacity.
{
    printf '%-*s\r\n' "$limit" 'BEGIN;'
    printf '%-*s\n' "$limit" 'SAVEPOINT e;'
    printf '%-*s\r\n' "$((limit + 1))" 'COMMIT;'
    printf 'ROLLBACK TO e;\nROLLBACK;\n.exit\n'
} | expect_output 'command too long'

for finish in COMMIT ROLLBACK; do
    rm -f "$database"
    expected=''
    if [ "$finish" = COMMIT ]; then
        expected='1 | alice | alice@example.com'
    fi
    expect_output "$expected" <<SQL
BEGIN;
INSERT INTO users VALUES (1, 'alice', 'alice@example.com');
SAVEPOINT $draft;
UPDATE users SET email = 'typo@example.com' WHERE id = 1;
ROLLBACK TO $draft;
RELEASE $draft;
$finish;
SELECT * FROM users;
.exit
SQL
    printf 'SELECT * FROM users;\n.exit\n' | expect_output "$expected"
done

# A malformed or unknown target must never fall back to a full rollback.
rm -f "$database"
expect_output 'error: no transaction is active
syntax error
error: no such savepoint
error: no such savepoint
2 | bob | bob@example.com' <<'SQL'
SAVEPOINT a;
BEGIN TRANSACTION;
insert 2 bob bob@example.com
SAVEPOINT a;
ROLLBACK TO;
ROLLBACK TO b;
RELEASE b;
DELETE FROM users WHERE id = 2;
rOlLbAcK  tO  A
ReLeAsE a
COMMIT TRANSACTION;
SELECT * FROM users;
.exit
SQL
printf 'SELECT * FROM users;\n.exit\n' | expect_output '2 | bob | bob@example.com'

# An embedded NUL must neither execute a partial command nor consume COMMIT.
rm -f "$database"
printf 'BEGIN;\nSAVEPOINT a;\ninsert 3 carol carol@example.com\nROLLBACK TO a\000junk;\nCOMMIT;\n.exit\n' |
    expect_output 'syntax error'
printf 'SELECT * FROM users;\n.exit\n' | expect_output '3 | carol | carol@example.com'

rm -f "$database"
output=$(printf "INSERT INTO users VALUES (1, 'alice', 'alice@example.com');\nSELECT * FROM users;\n.exit\n" | "$shell")
printf '%s\n' "$output" | grep -q "1 | alice | alice@example.com"

rm -f "$database"
output=$(printf "INSERT INTO users VALUES (1, 'alice', 'alice@example.com');\nUPDATE users SET username = 'alice2' WHERE id = 1;\nSELECT * FROM users WHERE id = 1;\nUPDATE users SET username = 'ghost' WHERE id = 99;\n.exit\n" | "$shell")
printf '%s\n' "$output" | grep -q "1 | alice2 | alice@example.com"
printf '%s\n' "$output" | grep -q "error: row not found"

rm -f "$database"
output=$(printf "INSERT INTO users VALUES (1, 'alice', 'alice@example.com');\nINSERT INTO users VALUES (2, 'bob', 'bob@example.com');\nDELETE FROM users WHERE id = 1;\nSELECT * FROM users;\nDELETE FROM users WHERE id = 99;\nDELETE FROM users;\n.exit\n" | "$shell")
printf '%s\n' "$output" | grep -q "2 | bob | bob@example.com"
if printf '%s\n' "$output" | grep -q "1 | alice"; then
    echo "deleted row still visible" >&2
    exit 1
fi
printf '%s\n' "$output" | grep -q "error: row not found"
printf '%s\n' "$output" | grep -q "syntax error"

rm -f "$database"
output=$(printf "INSERT INTO users VALUES (1, 'alice', 'alice@example.com');\nINSERT INTO users VALUES (2, 'alice', 'alice2@example.com');\nINSERT INTO users VALUES (3, 'bob', 'bob@example.com');\nSELECT * FROM users WHERE username = 'alice';\nSELECT * FROM users WHERE email = 'bob@example.com';\nSELECT * FROM users WHERE username = 'nobody';\n.exit\n" | "$shell")
printf '%s\n' "$output" | grep -q "1 | alice | alice@example.com"
printf '%s\n' "$output" | grep -q "2 | alice | alice2@example.com"
printf '%s\n' "$output" | grep -q "3 | bob | bob@example.com"
count=$(printf '%s\n' "$output" | grep -c "alice" || true)
if [ "$count" != "2" ]; then
    echo "predicate select printed $count alice lines, expected 2" >&2
    exit 1
fi

rm -f "$database"
output=$(printf "BEGIN;\nINSERT INTO users VALUES (1, 'alice', 'alice@example.com');\nROLLBACK;\nSELECT * FROM users;\nBEGIN;\nINSERT INTO users VALUES (2, 'bob', 'bob@example.com');\nCOMMIT;\nSELECT * FROM users;\nCOMMIT;\nBEGIN;\nBEGIN;\nROLLBACK;\n.exit\n" | "$shell")
if printf '%s\n' "$output" | grep -q "1 | alice"; then
    echo "rolled back row still visible" >&2
    exit 1
fi
printf '%s\n' "$output" | grep -q "2 | bob | bob@example.com"
printf '%s\n' "$output" | grep -q "error: no transaction is active"
printf '%s\n' "$output" | grep -q "error: cannot start a transaction within a transaction"

# Start each exit path from a separately committed row.
require_only_database() {
    set -- "$db_dir"/*
    if [ "$#" -ne 1 ] || [ "$1" != "$database" ] || [ ! -s "$database" ]; then
        echo "expected just the committed database" >&2
        exit 1
    fi
}

seed_transaction() {
    rm -f "$database"
    expect_output '1 | base | base@example.com' <<'SQL'
BEGIN;
INSERT INTO users VALUES (1, 'base', 'base@example.com');
COMMIT;
SELECT * FROM users;
.exit
SQL
    require_only_database
}

pending_rows='1 | edited | base@example.com
2 | ghost | ghost@example.com'

pending_transaction() {
    printf '%s\n' 'BEGIN;'
    if [ "$1" != plain ]; then
        printf '%s\n' 'SAVEPOINT A;'
    fi
    printf '%s\n' "UPDATE users SET username = 'edited' WHERE id = 1;" \
                  "INSERT INTO users VALUES (2, 'ghost', 'ghost@example.com');"
    if [ "$1" = released ]; then
        printf '%s\n' 'RELEASE A;'
    elif [ "$1" = active ]; then
        printf '%s\n' 'SAVEPOINT B;' 'DELETE FROM users WHERE id = 1;' 'ROLLBACK TO B;'
    fi
    printf '%s\n' 'SELECT * FROM users WHERE id = 1;' 'SELECT * FROM users WHERE id = 2;'
}

check_rolled_back() {
    expect_output '1 | base | base@example.com
error: row not found' <<'SQL'
SELECT * FROM users WHERE id = 1;
SELECT * FROM users WHERE id = 2;
.exit
SQL
    require_only_database
}

for state in released active; do
    seed_transaction
    { pending_transaction "$state"; printf '.exit\n'; } | expect_output "$pending_rows"
    # Check cleanup before a fresh open can discard a leftover journal.
    require_only_database
    check_rolled_back
done

poll_limit=${SQLITE_TEST_POLL_LIMIT:-100}
if ! [ "$poll_limit" -gt 0 ] 2>/dev/null; then
    echo "SQLITE_TEST_POLL_LIMIT must be a positive integer" >&2
    exit 1
fi

check_crash_recovery() {
    seed_transaction
    mkfifo txn_fifo
    # The writer may wake up before the child redirects stdout. Never poll
    # a missing file or accept the preceding run's rows and final prompt.
    : > txn.out
    "$shell" < txn_fifo >> txn.out 2>&1 &
    shell_pid=$!
    exec 3>txn_fifo
    pending_transaction "$1" >&3

    # Strip prompts before rows only. The final prompt must be present, with
    # both exact rows and no unexpected output on either stream.
    attempts=0
    while :; do
        response=$(sed "s/^\($prompt\)*\([[:digit:]]\)/\2/" txn.out)
        if [ "$response" = "$pending_rows
$prompt" ]; then
            break
        fi
        if grep -q 'error' txn.out || ! kill -0 "$shell_pid" 2>/dev/null ||
           [ "$attempts" -ge "$poll_limit" ]; then
            echo "shell did not confirm both pending rows ($1)" >&2
            cat txn.out >&2
            exit 1
        fi
        sleep 0.1
        attempts=$((attempts + 1))
    done

    kill -KILL "$shell_pid"
    status=0
    wait "$shell_pid" 2>/dev/null || status=$?
    shell_pid=
    exec 3>&-
    rm -f txn_fifo
    [ "$status" -gt 128 ] || { echo "shell exited before termination" >&2; exit 1; }

    # Discover the sidecar from this database, independent of its suffix.
    set -- "$database"?*
    if [ "$#" -ne 1 ] || [ ! -f "$1" ] || [ ! -s "$1" ]; then
        echo "expected one nonempty rollback journal after the crash" >&2
        exit 1
    fi
    check_rolled_back
}

check_crash_recovery plain
check_crash_recovery released
check_crash_recovery active

rm -f "$database"
expect_output '1 | alice | team@ex.com
2 | bob | bob@example.com
3 | alice | team@ex.com
2 | bob | bob@example.com' <<'SQL'
INSERT INTO users VALUES (1, 'alice', 'alice@example.com');
INSERT INTO users VALUES (2, 'bob', 'bob@example.com');
INSERT INTO users VALUES (3, 'alice', 'alice2@example.com');
UPDATE users SET email='team@ex.com' WHERE username='alice';
SELECT * FROM users;
DELETE FROM users WHERE username = 'alice';
SELECT * FROM users;
.exit
SQL
rm -f "$database"

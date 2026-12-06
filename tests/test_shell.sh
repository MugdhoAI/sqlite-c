#!/bin/sh
set -eu

database="build/sqlite.db"
rm -f "$database"

output=$(
    {
        printf "INSERT INTO users VALUES (1, 'alice', 'alice@example.com');"
        printf '%600s' ''
        printf '\nSELECT * FROM users;\n.exit\n'
    } | ./build/sqlite-c
)

printf '%s\n' "$output" | grep -q "command too long"
if printf '%s\n' "$output" | grep -q "1 | alice | alice@example.com"; then
    echo "oversized command was partially executed" >&2
    exit 1
fi

rm -f "$database"
output=$(printf "INSERT INTO users VALUES (1, 'alice', 'alice@example.com');\nSELECT * FROM users;\n.exit\n" | ./build/sqlite-c)
printf '%s\n' "$output" | grep -q "1 | alice | alice@example.com"

rm -f "$database"

rm -f "$database"
output=$(printf "INSERT INTO users VALUES (1, 'alice', 'alice@example.com');\nUPDATE users SET username = 'alice2' WHERE id = 1;\nSELECT * FROM users WHERE id = 1;\nUPDATE users SET username = 'ghost' WHERE id = 99;\n.exit\n" | ./build/sqlite-c)
printf '%s\n' "$output" | grep -q "1 | alice2 | alice@example.com"
printf '%s\n' "$output" | grep -q "error: row not found"

rm -f "$database"

rm -f "$database"
output=$(printf "INSERT INTO users VALUES (1, 'alice', 'alice@example.com');\nINSERT INTO users VALUES (2, 'bob', 'bob@example.com');\nDELETE FROM users WHERE id = 1;\nSELECT * FROM users;\nDELETE FROM users WHERE id = 99;\nDELETE FROM users;\n.exit\n" | ./build/sqlite-c)
printf '%s\n' "$output" | grep -q "2 | bob | bob@example.com"
if printf '%s\n' "$output" | grep -q "1 | alice"; then
    echo "deleted row still visible" >&2
    exit 1
fi
printf '%s\n' "$output" | grep -q "error: row not found"
printf '%s\n' "$output" | grep -q "syntax error"

rm -f "$database"

rm -f "$database"
output=$(printf "INSERT INTO users VALUES (1, 'alice', 'alice@example.com');\nINSERT INTO users VALUES (2, 'alice', 'alice2@example.com');\nINSERT INTO users VALUES (3, 'bob', 'bob@example.com');\nSELECT * FROM users WHERE username = 'alice';\nSELECT * FROM users WHERE email = 'bob@example.com';\nSELECT * FROM users WHERE username = 'nobody';\n.exit\n" | ./build/sqlite-c)
printf '%s\n' "$output" | grep -q "1 | alice | alice@example.com"
printf '%s\n' "$output" | grep -q "2 | alice | alice2@example.com"
printf '%s\n' "$output" | grep -q "3 | bob | bob@example.com"
count=$(printf '%s\n' "$output" | grep -c "alice" || true)
if [ "$count" != "2" ]; then
    echo "predicate select printed $count alice lines, expected 2" >&2
    exit 1
fi

rm -f "$database"

rm -f "$database" "$database-journal"
output=$(printf "BEGIN;\nINSERT INTO users VALUES (1, 'alice', 'alice@example.com');\nROLLBACK;\nSELECT * FROM users;\nBEGIN;\nINSERT INTO users VALUES (2, 'bob', 'bob@example.com');\nCOMMIT;\nSELECT * FROM users;\nCOMMIT;\nBEGIN;\nBEGIN;\nROLLBACK;\n.exit\n" | ./build/sqlite-c)
if printf '%s\n' "$output" | grep -q "1 | alice"; then
    echo "rolled back row still visible" >&2
    exit 1
fi
printf '%s\n' "$output" | grep -q "2 | bob | bob@example.com"
printf '%s\n' "$output" | grep -q "error: no transaction is active"
printf '%s\n' "$output" | grep -q "error: cannot start a transaction within a transaction"

#!/bin/sh
set -e

# Workaround for BusyBox gzip not supporting -h (required by LCOV 2.3+)
if ! gzip -h >/dev/null 2>&1; then
    cat << 'EOF' > /usr/local/bin/gzip
#!/bin/sh
for arg in "$@"; do
    if [ "$arg" = "-h" ] || [ "$arg" = "--help" ]; then
        exit 0
    fi
done
exec /bin/gzip "$@"
EOF
    chmod +x /usr/local/bin/gzip
fi

# Run tests and capture coverage
make clean
make coverage

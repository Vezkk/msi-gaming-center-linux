#!/usr/bin/env bash
# scripts/dev-auth.sh — Local development credential manager for MSI Gaming Center Linux.
#
# Requests developer credentials once, validates with sudo, and securely persists
# them in the user's desktop keyring (via Secret Service) or a restricted local vault.
set -euo pipefail

SERVICE="msi-gc-dev"
USER_NAME="${USER:-$(id -un)}"
CONFIG_DIR="${XDG_CONFIG_HOME:-$HOME/.config}/msi-gc-linux"
VAULT_DIR="$CONFIG_DIR/.auth"
VAULT_FILE="$VAULT_DIR/token.enc"

# Derive machine key for local fallback vault
get_fallback_key() {
    local m_id
    m_id="$(cat /etc/machine-id 2>/dev/null || cat /var/lib/dbus/machine-id 2>/dev/null || echo 'msi-gc-fallback-id')"
    printf '%s-%s-msi-gc-dev-auth' "$m_id" "$USER_NAME"
}

is_keyring_available() {
    command -v secret-tool >/dev/null 2>&1 || return 1
    # Check if secret-tool responds without error
    secret-tool lookup service "$SERVICE-probe" 2>/dev/null || true
    return 0
}

# Retrieve cached password
get_credential() {
    local pass=""
    if is_keyring_available; then
        pass="$(secret-tool lookup service "$SERVICE" user "$USER_NAME" type sudo-token 2>/dev/null || true)"
    fi

    if [ -z "$pass" ] && [ -f "$VAULT_FILE" ]; then
        local key
        key="$(get_fallback_key)"
        pass="$(openssl enc -d -aes-256-cbc -pbkdf2 -pass pass:"$key" -in "$VAULT_FILE" 2>/dev/null || true)"
    fi

    if [ -n "$pass" ]; then
        printf '%s\n' "$pass"
        return 0
    fi
    return 1
}

# Store verified password
store_credential() {
    local pass="$1"
    local stored=0

    if is_keyring_available; then
        if printf '%s' "$pass" | secret-tool store --label="MSI Gaming Center Linux Dev Auth" \
            service "$SERVICE" user "$USER_NAME" type sudo-token 2>/dev/null; then
            stored=1
        fi
    fi

    # Always ensure fallback vault exists as backup/headless fallback
    mkdir -p -m 0700 "$VAULT_DIR"
    local key
    key="$(get_fallback_key)"
    if printf '%s' "$pass" | openssl enc -aes-256-cbc -pbkdf2 -pass pass:"$key" -out "$VAULT_FILE" 2>/dev/null; then
        chmod 0600 "$VAULT_FILE"
        stored=1
    fi

    [ "$stored" -eq 1 ]
}

# Prompt user interactively for password
prompt_password() {
    local pass=""
    if [ -t 0 ]; then
        # Terminal prompt
        read -s -r -p "Enter sudo password for MSI Gaming Center local development: " pass
        echo "" >&2
    elif command -v kdialog >/dev/null 2>&1 && [ -n "${DISPLAY:-${WAYLAND_DISPLAY:-}}" ]; then
        pass="$(kdialog --password "Enter sudo password for MSI Gaming Center local development:" 2>/dev/null || true)"
    elif command -v zenity >/dev/null 2>&1 && [ -n "${DISPLAY:-${WAYLAND_DISPLAY:-}}" ]; then
        pass="$(zenity --password --title="MSI Gaming Center Dev Auth" 2>/dev/null || true)"
    else
        read -s -r -p "Enter sudo password for MSI Gaming Center local development: " pass
        echo "" >&2
    fi
    printf '%s' "$pass"
}

# Verify password with sudo
verify_sudo() {
    local pass="$1"
    [ -n "$pass" ] || return 1
    printf '%s\n' "$pass" | sudo -S -v >/dev/null 2>&1
}

cmd_setup() {
    local pass="${1:-}"
    if [ -z "$pass" ]; then
        pass="$(prompt_password)"
    fi

    if [ -z "$pass" ]; then
        echo "dev-auth: password prompt was cancelled or empty" >&2
        return 1
    fi

    echo "==> Verifying credential with sudo..." >&2
    if ! verify_sudo "$pass"; then
        echo "dev-auth: authentication failed (incorrect sudo password)" >&2
        return 1
    fi

    echo "==> Storing credential securely for local development..." >&2
    if store_credential "$pass"; then
        echo "dev-auth: credential successfully cached (initial setup complete)" >&2
        return 0
    else
        echo "dev-auth: failed to store credential in keyring or local vault" >&2
        return 1
    fi
}

cmd_verify() {
    local pass
    if ! pass="$(get_credential)"; then
        echo "dev-auth: no cached credential found" >&2
        return 1
    fi
    if verify_sudo "$pass"; then
        echo "dev-auth: cached credential is valid" >&2
        return 0
    else
        echo "dev-auth: cached credential is invalid or expired" >&2
        return 1
    fi
}

cmd_status() {
    local has_keyring=0
    local has_vault=0

    if is_keyring_available; then
        local kp
        kp="$(secret-tool lookup service "$SERVICE" user "$USER_NAME" type sudo-token 2>/dev/null || true)"
        [ -n "$kp" ] && has_keyring=1
    fi

    [ -f "$VAULT_FILE" ] && has_vault=1

    if [ "$has_keyring" -eq 1 ] && [ "$has_vault" -eq 1 ]; then
        echo "dev-auth: cached (Keyring + Local Vault)"
    elif [ "$has_keyring" -eq 1 ]; then
        echo "dev-auth: cached (Keyring)"
    elif [ "$has_vault" -eq 1 ]; then
        echo "dev-auth: cached (Local Vault)"
    else
        echo "dev-auth: not cached"
        return 1
    fi

    local pass
    if pass="$(get_credential)" && verify_sudo "$pass"; then
        echo "dev-auth: validation OK (password verified with sudo)"
        return 0
    else
        echo "dev-auth: validation FAILED (cached password rejected by sudo)"
        return 1
    fi
}

cmd_clear() {
    if is_keyring_available; then
        secret-tool clear service "$SERVICE" user "$USER_NAME" type sudo-token 2>/dev/null || true
    fi
    rm -f "$VAULT_FILE" 2>/dev/null || true
    sudo -k 2>/dev/null || true
    echo "dev-auth: cached credentials cleared"
}

case "${1:-status}" in
    --setup|setup)
        shift || true
        cmd_setup "${1:-}"
        ;;
    --get|get)
        get_credential
        ;;
    --verify|verify)
        cmd_verify
        ;;
    --status|status)
        cmd_status
        ;;
    --clear|clear)
        cmd_clear
        ;;
    -h|--help|help)
        echo "Usage: $0 [--setup [pass] | --get | --verify | --status | --clear]"
        exit 0
        ;;
    *)
        echo "dev-auth: unknown command: $1 (see --help)" >&2
        exit 1
        ;;
esac

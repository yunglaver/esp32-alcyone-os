# Telegram on Alcyone OS

## Scope
- Direct MTProto 2.0 authorization of an ordinary user account.
- This stage ends at a persistent authorized session.
- Dialogs, messages, updates and media are deliberately absent.

## Existing OS integration
- `system/wifi_service`: handshake starts only after `got IP`.
- `system/clock_service`: supplies time for MTProto message IDs.
- Existing `multitap`, menu UI and `app_manager`: all login screens.
- Telegram opens explicitly from Main Menu; no login UI runs at boot.

## Architecture
- Abridged TCP transport and a small TL codec for required constructors only.
- One background worker prevents network/SRP work from blocking the UI loop.
- Packet buffers use PSRAM; no message store or TDLib is included.
- ESP-IDF mbedTLS provides SHA, AES, RSA/MPI and PBKDF2 primitives.
- Auth-key exchange follows `req_pq_multi`, RSA_PAD and authenticated DH.
- Encrypted RPC handles containers, salts, clock correction and RPC errors.
- User flow is `auth.sendCode`, `auth.signIn`, then SRP `auth.checkPassword` if needed.
- `PHONE_MIGRATE_x` creates an unauthorised key on the requested production DC.

## Session and credentials
- NVS stores auth key/id, DC, server salt, time offset and authorization state.
- `auth_key_valid` and `user_authorized` are separate runtime states.
- Session ID is regenerated on reconnect; code and 2FA password are never stored.
- Password buffers and SRP intermediates are explicitly cleared.
- API ID/hash are build configuration values from `menuconfig`, not source literals.
- Revoked/expired session RPC errors clear user authorization.

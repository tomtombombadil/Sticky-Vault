# Encrypted vault: a KeePass KDBX 4 file on the microSD card, PIN quick
# unlock, decrypted into PSRAM only while unlocked.
# argon2/ = the Argon2 reference code (CC0 / Apache 2.0, P-H-C/phc-winner-argon2).
idf_component_register(
    SRCS "vault.c" "kdbx.c" "kp_db.c" "kp_totp.c" "inflate.c" "pin_record.c" "key_msg.c" "nvs_scrub.c" "code_box.c"
         "argon2/src/argon2.c" "argon2/src/core.c" "argon2/src/encoding.c"
         "argon2/src/ref.c" "argon2/src/thread.c" "argon2/src/blake2/blake2b.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "." "argon2/include" "argon2/src"
    REQUIRES mbedtls board totp
    PRIV_REQUIRES nvs_flash esp_timer fatfs vfs esp_partition)
target_compile_definitions(${COMPONENT_LIB} PRIVATE ARGON2_NO_THREADS)
# The reference code has unused parameters and sign comparisons; keep our
# own files on full warnings.
set_source_files_properties(
    argon2/src/argon2.c argon2/src/core.c argon2/src/encoding.c argon2/src/ref.c
    argon2/src/thread.c argon2/src/blake2/blake2b.c
    PROPERTIES COMPILE_OPTIONS "-Wno-unused-parameter;-Wno-sign-compare;-Wno-type-limits")

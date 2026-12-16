# Encrypted vault on the microSD card, decrypted into PSRAM after PIN unlock.
# Interface only so far.
idf_component_register(INCLUDE_DIRS "include" REQUIRES mbedtls board)

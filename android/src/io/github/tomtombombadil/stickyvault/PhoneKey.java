package io.github.tomtombombadil.stickyvault;

import android.security.keystore.KeyGenParameterSpec;
import android.security.keystore.KeyProperties;
import android.security.keystore.StrongBoxUnavailableException;

import java.nio.charset.StandardCharsets;
import java.security.GeneralSecurityException;
import java.security.KeyStore;
import java.util.Arrays;

import javax.crypto.KeyGenerator;
import javax.crypto.Mac;
import javax.crypto.SecretKey;

/**
 * This phone's half of the key (components/vault/pin_record.h). The key is made in the
 * phone's secure hardware and can't be read out, not even by this app: it only answers
 * questions. Uninstalling the app deletes it.
 */
final class PhoneKey {
    private static final String STORE = "AndroidKeyStore";
    private static final String NAME = "sticky-vault-phone-key-1";
    private static final byte[] USE = "Sticky Vault phone key 1".getBytes(StandardCharsets.US_ASCII);

    private PhoneKey() {}

    private static SecretKey load() throws Exception {
        final KeyStore store = KeyStore.getInstance(STORE);
        store.load(null);
        return (SecretKey) store.getKey(NAME, null);
    }

    /** Does this phone still have its key? A reinstalled app doesn't. */
    static synchronized boolean exists() throws Exception {
        return load() != null;
    }

    private static SecretKey make(boolean strongBox) throws GeneralSecurityException {
        final KeyGenerator maker = KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_HMAC_SHA256, STORE);
        maker.init(new KeyGenParameterSpec.Builder(NAME, KeyProperties.PURPOSE_SIGN)
                .setIsStrongBoxBacked(strongBox).build());
        return maker.generateKey();
    }

    /** The 16-byte answer to a question, or null without a key (and not allowed to make one). */
    static synchronized byte[] answer(byte[] question, boolean mayMake) throws Exception {
        SecretKey key = load();
        if (key == null && !mayMake) return null;
        if (key == null) {
            try {
                key = make(true);
            } catch (StrongBoxUnavailableException e) {
                key = make(false);  // no separate security chip: the processor's secure part
            }
        }
        final Mac mac = Mac.getInstance("HmacSHA256");
        mac.init(key);
        mac.update(USE);
        return Arrays.copyOf(mac.doFinal(question), 16);
    }
}

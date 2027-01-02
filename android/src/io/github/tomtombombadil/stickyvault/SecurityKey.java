package io.github.tomtombombadil.stickyvault;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.math.BigInteger;
import java.nio.charset.StandardCharsets;
import java.security.GeneralSecurityException;
import java.security.KeyFactory;
import java.security.KeyPair;
import java.security.KeyPairGenerator;
import java.security.MessageDigest;
import java.security.SecureRandom;
import java.security.interfaces.ECPublicKey;
import java.security.spec.ECGenParameterSpec;
import java.security.spec.ECPoint;
import java.security.spec.ECPublicKeySpec;
import java.util.Arrays;
import java.util.List;
import java.util.Map;

import javax.crypto.Cipher;
import javax.crypto.KeyAgreement;
import javax.crypto.Mac;
import javax.crypto.spec.IvParameterSpec;
import javax.crypto.spec.SecretKeySpec;

/**
 * Talks to a security key (YubiKey, Feitian, uTrust...) held to the phone: FIDO2 (CTAP 2)
 * over NFC. Only what the Sticky needs: make an entry with hmac-secret, and ask it. No
 * Android in here: android/test runs it on a PC against a pretend key.
 */
final class SecurityKey {
    /** No other website or app that goes through a browser can ask for this name. */
    static final String SITE = "sticky-vault.tomtombombadil.github.io";

    interface Link {
        byte[] send(byte[] apdu) throws IOException;
    }

    /** The key said no. `code` is the one of CTAP 2. */
    static final class Refused extends IOException {
        static final int NOT_HERE = 0x2E, PIN_WRONG = 0x31, PIN_BLOCKED = 0x32, PIN_PAUSED = 0x34, PIN_NEEDED = 0x36;
        private static final long serialVersionUID = 1;
        final int code;

        Refused(int code) {
            super(String.format("The key refused (0x%02X)", code));
            this.code = code;
        }
    }

    static final class Answer {
        byte[] first, second;
        boolean pinUsed;
    }

    private static final int MAKE = 1, ASK = 2, INFO = 4, PIN = 6;
    private final Link link;
    private final SecureRandom random = new SecureRandom();
    final String versions;
    final boolean hasPin, hasSecret;

    SecurityKey(Link link) throws IOException {
        this.link = link;
        final byte[] hello = exchange(new byte[] {0, (byte) 0xA4, 4, 0, 8, (byte) 0xA0, 0, 0, 6, 0x47, 0x2F, 0, 1, 0});
        if (hello == null) throw new IOException("This is not a FIDO2 security key");
        final Map<?, ?> info = command(INFO, null);
        versions = String.valueOf(info.get(1L));
        final Object options = info.get(4L), extensions = info.get(2L);
        hasPin = options instanceof Map && Boolean.TRUE.equals(((Map<?, ?>) options).get("clientPin"));
        hasSecret = extensions instanceof List && ((List<?>) extensions).contains("hmac-secret");
    }

    // ---- NFC: short commands in a chain, as every key takes them ----

    /** Null if the key doesn't know it. */
    private byte[] exchange(byte[] apdu) throws IOException {
        final ByteArrayOutputStream all = new ByteArrayOutputStream();
        byte[] r = link.send(apdu);
        for (;;) {
            if (r == null || r.length < 2) throw new IOException("No answer from the key");
            all.write(r, 0, r.length - 2);
            final int a = r[r.length - 2] & 0xFF, b = r[r.length - 1] & 0xFF;
            if (a == 0x90 && b == 0) return all.toByteArray();
            if (a == 0x61) r = link.send(new byte[] {0, (byte) 0xC0, 0, 0, (byte) b});            // more to fetch
            else if (a == 0x91) r = link.send(new byte[] {(byte) 0x80, 0x11, 0, 0, 0});           // still busy
            else return null;
            if (all.size() > 8192) throw new IOException("The key's answer is too long");
        }
    }

    private Map<?, ?> command(int what, Map<Object, Object> with) throws IOException {
        final byte[] body = with == null ? new byte[0] : Cbor.encode(with), all = new byte[1 + body.length];
        all[0] = (byte) what;
        System.arraycopy(body, 0, all, 1, body.length);
        byte[] r = null;
        for (int at = 0; at < all.length; at += 240) {
            final int n = Math.min(240, all.length - at);
            final boolean last = at + n == all.length;
            final byte[] apdu = new byte[5 + n + (last ? 1 : 0)];
            apdu[0] = (byte) (last ? 0x80 : 0x90);
            apdu[1] = 0x10;
            apdu[4] = (byte) n;
            System.arraycopy(all, at, apdu, 5, n);
            r = exchange(apdu);
            if (r == null) throw new IOException("The key didn't take the command");
        }
        if (r == null || r.length == 0) throw new IOException("The key's answer is empty");
        if (r[0] != 0) throw new Refused(r[0] & 0xFF);
        return r.length == 1 ? Cbor.map() : Cbor.decodeMap(r, 1);
    }

    // ---- The secret shared for one tap (PIN protocol 1) ----

    private static byte[] sha(byte[] in) throws GeneralSecurityException {
        return MessageDigest.getInstance("SHA-256").digest(in);
    }

    private static byte[] aes(int mode, byte[] key, byte[] in) throws GeneralSecurityException {
        final Cipher c = Cipher.getInstance("AES/CBC/NoPadding");
        c.init(mode, new SecretKeySpec(key, "AES"), new IvParameterSpec(new byte[16]));
        return c.doFinal(in);
    }

    private static byte[] sign(byte[] key, byte[] in) throws GeneralSecurityException {
        final Mac m = Mac.getInstance("HmacSHA256");
        m.init(new SecretKeySpec(key, "HmacSHA256"));
        return Arrays.copyOf(m.doFinal(in), 16);
    }

    private static byte[] bytes32(BigInteger n) {
        final byte[] b = n.toByteArray(), out = new byte[32];
        final int len = Math.min(32, b.length);
        System.arraycopy(b, b.length - len, out, 32 - len, len);
        return out;
    }

    private static byte[] bytes(Map<?, ?> m, Object key) throws IOException {
        final Object o = m.get(key);
        if (!(o instanceof byte[])) throw new IOException("The key's answer makes no sense");
        return (byte[]) o;
    }

    private static final class Shared {
        byte[] secret;
        Map<Object, Object> ours;
    }

    private Shared share() throws IOException, GeneralSecurityException {
        final Object theirs = command(PIN, Cbor.map(1, 1, 2, 2)).get(1L);
        if (!(theirs instanceof Map)) throw new IOException("The key's answer makes no sense");
        final KeyPairGenerator maker = KeyPairGenerator.getInstance("EC");
        maker.initialize(new ECGenParameterSpec("secp256r1"), random);
        final KeyPair pair = maker.generateKeyPair();
        final ECPublicKey mine = (ECPublicKey) pair.getPublic();
        final ECPoint point = new ECPoint(new BigInteger(1, bytes((Map<?, ?>) theirs, -2L)),
                new BigInteger(1, bytes((Map<?, ?>) theirs, -3L)));
        final KeyAgreement agree = KeyAgreement.getInstance("ECDH");
        agree.init(pair.getPrivate());
        agree.doPhase(KeyFactory.getInstance("EC").generatePublic(new ECPublicKeySpec(point, mine.getParams())), true);
        final Shared s = new Shared();
        s.secret = sha(agree.generateSecret());
        s.ours = Cbor.map(1, 2, 3, -25, -1, 1, -2, bytes32(mine.getW().getAffineX()), -3, bytes32(mine.getW().getAffineY()));
        return s;
    }

    /** How many wrong PINs the key still allows. */
    int pinTries() throws IOException {
        final Object n = command(PIN, Cbor.map(1, 1, 2, 1)).get(3L);
        return n instanceof Long ? ((Long) n).intValue() : -1;
    }

    // ---- What the Sticky needs ----

    /** Makes the entry and returns its name. The key's PIN is needed if it has one; one try only. */
    byte[] make(String pin) throws IOException, GeneralSecurityException {
        final byte[] hash = new byte[32], user = new byte[16];
        random.nextBytes(hash);
        random.nextBytes(user);
        final Map<Object, Object> with = Cbor.map(1, hash, 2, Cbor.map("id", SITE, "name", "Sticky Vault"),
                3, Cbor.map("id", user, "name", "sticky", "displayName", "Sticky Vault"),
                4, List.of(Cbor.map("alg", -7, "type", "public-key")), 6, Cbor.map("hmac-secret", true));
        if (hasPin) {
            final Shared s = share();
            final byte[] half = Arrays.copyOf(sha(pin.getBytes(StandardCharsets.UTF_8)), 16);
            final byte[] token = aes(Cipher.DECRYPT_MODE, s.secret, bytes(command(PIN,
                    Cbor.map(1, 1, 2, 5, 3, s.ours, 6, aes(Cipher.ENCRYPT_MODE, s.secret, half))), 2L));
            Arrays.fill(half, (byte) 0);
            with.put(8, sign(token, hash));
            with.put(9, 1);
            Arrays.fill(token, (byte) 0);
        }
        final byte[] data = bytes(command(MAKE, with), 2L);
        if (data.length < 55 || (data[32] & 0x40) == 0) throw new IOException("The key made no entry");
        final int len = (data[53] & 0xFF) << 8 | data[54] & 0xFF;
        if (data.length < 55 + len) throw new IOException("The key's answer is cut off");
        final int after = Cbor.skip(data, 55 + len);
        if ((data[32] & 0x80) == 0 || !Boolean.TRUE.equals(Cbor.decodeMap(data, after).get("hmac-secret"))) {
            throw new IOException("This key can't give secret answers");
        }
        return Arrays.copyOfRange(data, 55, 55 + len);
    }

    /** The secret answers to two questions of 32 bytes. No PIN: holding the key to the phone is enough. */
    Answer ask(byte[] entry, byte[] first, byte[] second) throws IOException, GeneralSecurityException {
        final Shared s = share();
        final byte[] hash = new byte[32], both = Arrays.copyOf(first, 64);
        random.nextBytes(hash);
        System.arraycopy(second, 0, both, 32, 32);
        final byte[] hidden = aes(Cipher.ENCRYPT_MODE, s.secret, both);
        final byte[] data = bytes(command(ASK, Cbor.map(1, SITE, 2, hash, 3, List.of(Cbor.map("id", entry, "type", "public-key")),
                4, Cbor.map("hmac-secret", Cbor.map(1, s.ours, 2, hidden, 3, sign(s.secret, hidden))))), 2L);
        if (data.length < 38 || (data[32] & 0x80) == 0) throw new IOException("The key gave no secret answer");
        final byte[] out = aes(Cipher.DECRYPT_MODE, s.secret, bytes(Cbor.decodeMap(data, 37), "hmac-secret"));
        if (out.length != 64) throw new IOException("The key gave no secret answer");
        final Answer a = new Answer();
        a.first = Arrays.copyOf(out, 32);
        a.second = Arrays.copyOfRange(out, 32, 64);
        a.pinUsed = (data[32] & 4) != 0;
        Arrays.fill(out, (byte) 0);
        return a;
    }
}

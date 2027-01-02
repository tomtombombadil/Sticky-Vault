package io.github.tomtombombadil.stickyvault;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.math.BigInteger;
import java.security.*;
import java.security.interfaces.ECPublicKey;
import java.security.spec.*;
import java.util.*;
import javax.crypto.*;
import javax.crypto.spec.*;

/** SecurityKey against a pretend key that checks everything a real one does. Run by CI on a PC. */
public final class SecurityKeyTest {
    static void check(boolean ok, String what) { if (!ok) throw new AssertionError(what); }
    static String hex(byte[] b) { final StringBuilder s = new StringBuilder(); for (byte x : b) s.append(String.format("%02x", x)); return s.toString(); }

    static final class Fake implements SecurityKey.Link {
        final SecureRandom r = new SecureRandom();
        final KeyPair pair; final byte[] token = new byte[32], secret = new byte[32]; byte[] id = new byte[64];
        String pin = "1234"; int tries = 8, busy, cut = 200; boolean secretAtMake; ByteArrayOutputStream in = new ByteArrayOutputStream(); byte[] out = new byte[0]; int pins;
        Fake() throws Exception {
            final KeyPairGenerator g = KeyPairGenerator.getInstance("EC"); g.initialize(new ECGenParameterSpec("secp256r1")); pair = g.generateKeyPair();
            r.nextBytes(token); r.nextBytes(secret); r.nextBytes(id);
        }
        static byte[] b32(BigInteger n) { final byte[] o = new byte[32]; for (int i = 31; i >= 0; i--) { o[i] = n.byteValue(); n = n.shiftRight(8); } return o; }
        static byte[] mac(byte[] k, byte[] d, int n) throws Exception { final Mac m = Mac.getInstance("HmacSHA256"); m.init(new SecretKeySpec(k, "x")); return Arrays.copyOf(m.doFinal(d), n); }
        static byte[] aes(int mode, byte[] k, byte[] d) throws Exception { final Cipher c = Cipher.getInstance("AES/CBC/NoPadding"); c.init(mode, new SecretKeySpec(k, "AES"), new IvParameterSpec(new byte[16])); return c.doFinal(d); }
        byte[] shared(Map<?, ?> k) throws Exception {
            check(k.get(1L).equals(2L) && k.get(3L).equals(-25L) && k.get(-1L).equals(1L), "cose key");
            final ECPoint p = new ECPoint(new BigInteger(1, (byte[]) k.get(-2L)), new BigInteger(1, (byte[]) k.get(-3L)));
            final KeyAgreement a = KeyAgreement.getInstance("ECDH"); a.init(pair.getPrivate());
            a.doPhase(KeyFactory.getInstance("EC").generatePublic(new ECPublicKeySpec(p, ((ECPublicKey) pair.getPublic()).getParams())), true);
            return MessageDigest.getInstance("SHA-256").digest(a.generateSecret());
        }
        byte[] part() {  // the next piece of the answer
            if (busy > 0) { busy--; return new byte[] {(byte) 0x91, 0}; }
            final int n = Math.min(cut, out.length); final byte[] p = Arrays.copyOf(out, n + 2); out = Arrays.copyOfRange(out, n, out.length);
            p[n] = (byte) (out.length > 0 ? 0x61 : 0x90); p[n + 1] = (byte) (out.length > 255 ? 0 : out.length); return p;
        }
        @Override public byte[] send(byte[] a) throws IOException {
            check(a.length <= 261, "short commands only");
            if (a[1] == (byte) 0xA4) { check(hex(a).equals("00a4040008a0000006472f000100"), "select"); out = "U2F_V2".getBytes(); return part(); }
            if (a[1] == (byte) 0xC0 || a[1] == 0x11) return part();
            check(a[1] == 0x10, "ins"); final int n = a[4] & 0xFF; in.write(a, 5, n);
            if (a[0] == (byte) 0x90) { check(a.length == 5 + n, "chain"); return new byte[] {(byte) 0x90, 0}; }
            check(a[0] == (byte) 0x80 && a.length == 6 + n, "last"); final byte[] m = in.toByteArray(); in.reset();
            try { out = run(m); } catch (Exception e) { throw new AssertionError(e); }
            return part();
        }
        byte[] ok(Object o) { final byte[] c = Cbor.encode(o), p = new byte[c.length + 1]; System.arraycopy(c, 0, p, 1, c.length); return p; }
        byte[] run(byte[] m) throws Exception {
            if (m[0] == 4) return ok(Cbor.map(1, List.of("FIDO_2_0"), 2, List.of("hmac-secret"), 3, new byte[16], 4, Cbor.map("rk", true, "clientPin", pin != null)));
            final Map<?, ?> q = Cbor.decodeMap(m, 1);
            check(Arrays.equals(Cbor.encode(q), Arrays.copyOfRange(m, 1, m.length)), "round trip");
            if (m[0] == 6) {
                check(q.get(1L).equals(1L), "protocol");
                if (q.get(2L).equals(1L)) return ok(Cbor.map(3, tries));
                if (q.get(2L).equals(2L)) { final ECPoint w = ((ECPublicKey) pair.getPublic()).getW(); return ok(Cbor.map(1, Cbor.map(1, 2, 3, -25, -1, 1, -2, b32(w.getAffineX()), -3, b32(w.getAffineY())))); }
                check(q.get(2L).equals(5L), "sub"); pins++;
                final byte[] s = shared((Map<?, ?>) q.get(3L)), want = Arrays.copyOf(MessageDigest.getInstance("SHA-256").digest(pin.getBytes()), 16);
                if (!Arrays.equals(want, aes(Cipher.DECRYPT_MODE, s, (byte[]) q.get(6L)))) { tries--; return new byte[] {0x31}; }
                tries = 8; return ok(Cbor.map(2, aes(Cipher.ENCRYPT_MODE, s, token)));
            }
            final ByteArrayOutputStream d = new ByteArrayOutputStream(); busy = 3;
            if (m[0] == 1) {
                if (pin != null) { if (q.get(8L) == null) return new byte[] {0x36}; check(q.get(9L).equals(1L) && Arrays.equals((byte[]) q.get(8L), mac(token, (byte[]) q.get(1L), 16)), "pin auth"); }
                secretAtMake = Boolean.TRUE.equals(((Map<?, ?>) q.get(6L)).get("hmac-secret"));
                check(((Map<?, ?>) q.get(2L)).get("id").equals(SecurityKey.SITE), "site");
                d.write(new byte[32]); d.write(0xC1); d.write(new byte[20]); d.write(0); d.write(id.length); d.write(id);
                d.write(Cbor.encode(Cbor.map(1, 2, 3, -7, -1, 1, -2, new byte[32], -3, new byte[32]))); d.write(Cbor.encode(Cbor.map("hmac-secret", true)));
                return ok(Cbor.map(1, "packed", 2, d.toByteArray(), 3, Cbor.map("x5c", List.of(new byte[900]))));
            }
            check(m[0] == 2 && q.get(1L).equals(SecurityKey.SITE) && q.get(6L) == null, "ask without a PIN");
            if (!secretAtMake) return new byte[] {(byte) 0xFF};  // as the uTrust does
            if (!Arrays.equals((byte[]) ((Map<?, ?>) ((List<?>) q.get(3L)).get(0)).get("id"), id)) return new byte[] {0x2E};
            final Map<?, ?> h = (Map<?, ?>) ((Map<?, ?>) q.get(4L)).get("hmac-secret"); final byte[] s = shared((Map<?, ?>) h.get(1L)), e = (byte[]) h.get(2L);
            check(Arrays.equals((byte[]) h.get(3L), mac(s, e, 16)), "salt auth");
            final byte[] salts = aes(Cipher.DECRYPT_MODE, s, e), o = new byte[64]; check(salts.length == 64, "two salts");
            System.arraycopy(mac(secret, Arrays.copyOf(salts, 32), 32), 0, o, 0, 32); System.arraycopy(mac(secret, Arrays.copyOfRange(salts, 32, 64), 32), 0, o, 32, 32);
            d.write(new byte[32]); d.write(0x81); d.write(new byte[4]); d.write(Cbor.encode(Cbor.map("hmac-secret", aes(Cipher.ENCRYPT_MODE, s, o))));
            return ok(Cbor.map(2, d.toByteArray(), 3, new byte[70]));
        }
    }

    public static void main(String[] args) throws Exception {
        // Examples from RFC 8949, appendix A.
        check(hex(Cbor.encode(List.of(1, List.of(2, 3), List.of(4, 5)))).equals("8201820203820405".replace("82018202", "83018202")), "list");
        check(hex(Cbor.encode(Cbor.map("a", 1, "b", List.of(2, 3)))).equals("a26161016162820203"), "map");
        check(hex(Cbor.encode(List.of(23, 24, 1000, -1, -10, -100, true))).equals("87171818" + "1903e8" + "20" + "29" + "3863" + "f5"), "numbers");
        for (int len : new int[] {48, 64, 192}) for (int cut : new int[] {1, 200, 256}) {
            final Fake f = new Fake(); f.cut = cut; f.id = new byte[len]; f.r.nextBytes(f.id);
            if (cut == 1 && len > 48) continue;
            final byte[][] q = new byte[3][32]; for (byte[] x : q) f.r.nextBytes(x);
            final byte[] entry = new SecurityKey(f).make("1234"); check(Arrays.equals(entry, f.id), "entry " + len);
            final SecurityKey.Answer a = new SecurityKey(f).ask(entry, q[0], q[1]), b = new SecurityKey(f).ask(entry, q[1], q[2]);
            check(Arrays.equals(a.first, Fake.mac(f.secret, q[0], 32)) && Arrays.equals(a.second, b.first) && !Arrays.equals(a.first, a.second) && !a.pinUsed, "answers");
            check(f.pins == 1, "the PIN once");
        }
        final Fake f = new Fake();
        try { new SecurityKey(f).make("9999"); check(false, "wrong PIN taken"); } catch (SecurityKey.Refused e) { check(e.code == SecurityKey.Refused.PIN_WRONG, "code"); }
        check(f.pins == 1 && f.tries == 7 && new SecurityKey(f).pinTries() == 7, "one try only");
        f.pin = null; final SecurityKey k = new SecurityKey(f); check(!k.hasPin && k.hasSecret && k.make("").length == 64, "no PIN");
        try { new SecurityKey(a -> new byte[] {0x6A, (byte) 0x82}); check(false, "no key"); } catch (IOException e) { check(!(e instanceof SecurityKey.Refused), "other card"); }
        // A key that isn't the one: said so, not an error.
        final Fake other = new Fake(); other.secretAtMake = true;
        try { new SecurityKey(other).ask(new byte[64], new byte[32], new byte[32]); check(false, "other key"); }
        catch (SecurityKey.Refused e) { check(e.code == SecurityKey.Refused.NOT_HERE, "other key code"); }
        // The Sticky's messages (components/vault/include/key_msg.h).
        final byte[] ask = new byte[2 + 65 + 48 + 65 + 192]; for (int i = 2; i < ask.length; i++) ask[i] = (byte) i; ask[0] = 1; ask[1] = 2; ask[66] = 48; ask[179] = (byte) 192;
        final KeyAsk u = new KeyAsk(ask); check(!u.add && u.keys.size() == 2 && u.keys.get(0).entry.length == 48 && u.keys.get(1).entry.length == 192
                && u.keys.get(0).next[0] == 34 && u.keys.get(1).now[0] == 115, "unlock question");
        final SecurityKey.Answer two = new SecurityKey.Answer(); two.first = new byte[32]; two.second = new byte[32]; two.first[0] = 7; two.second[31] = 9;
        final byte[] back = u.unlock(1, two); check(back.length == 74 && back[0] == 1 && back[1] == 2 && back[8] == 9 && back[9] == 1 && back[10] == 7 && back[73] == 9, "unlock answer");
        final KeyAsk ad = new KeyAsk(Arrays.copyOf(new byte[] {2, 5}, 65)); final byte[] made = ad.added(new byte[] {3, 4}, two);
        check(ad.add && made.length == 76 && made[0] == 2 && made[1] == 5 && made[9] == 7 && made[72] == 9 && made[73] == 2 && made[75] == 4, "add");
        for (int n = 0; n < ask.length; n++) { try { new KeyAsk(Arrays.copyOf(ask, n)); check(false, "cut " + n); } catch (IOException e) { /* right */ } }
        // Nonsense from a broken card must not crash the app: only IOException comes out.
        final Random r = new Random(1); int bad = 0;
        for (int i = 0; i < 200000; i++) { final byte[] b = new byte[r.nextInt(40)]; r.nextBytes(b); try { Cbor.decodeMap(b, 0); } catch (IOException e) { bad++; } }
        check(bad > 100000, "nonsense"); System.out.println("security key: ok");
    }
}

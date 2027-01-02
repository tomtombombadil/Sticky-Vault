package io.github.tomtombombadil.stickyvault;

import java.io.IOException;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/** The Sticky's question for a security key and the answer: components/vault/include/key_msg.h. No Android in here. */
final class KeyAsk {
    static final class One {
        byte[] now, next, entry;  // the two questions, and the key's name for its entry
    }

    final boolean add;
    final List<One> keys = new ArrayList<>();  // to add one: a single one without an entry
    private final byte[] id;

    KeyAsk(byte[] in) throws IOException {
        if (in.length < 2 || (in[0] != 1 && in[0] != 2)) throw new IOException("Unknown question");
        add = in[0] == 2;
        int at = add ? 1 : 2;
        final int n = add ? 1 : in[1];
        for (int i = 0; i < n; i++) {
            final One k = new One();
            k.now = part(in, at, 32);
            k.next = part(in, at + 32, 32);
            at += 64;
            if (!add) {
                final int len = part(in, at, 1)[0] & 0xFF;
                k.entry = part(in, at + 1, len);
                at += 1 + len;
            }
            keys.add(k);
        }
        if (keys.isEmpty() || at != in.length) throw new IOException("The question is damaged");
        id = Arrays.copyOf(keys.get(0).now, 8);
    }

    private static byte[] part(byte[] in, int at, int len) throws IOException {
        if (at + len > in.length) throw new IOException("The question is cut off");
        return Arrays.copyOfRange(in, at, at + len);
    }

    byte[] unlock(int which, SecurityKey.Answer a) {
        final byte[] out = new byte[74];
        out[0] = 1;
        System.arraycopy(id, 0, out, 1, 8);
        out[9] = (byte) which;
        System.arraycopy(a.first, 0, out, 10, 32);
        System.arraycopy(a.second, 0, out, 42, 32);
        return out;
    }

    byte[] added(byte[] entry, SecurityKey.Answer a) throws IOException {
        if (entry.length == 0 || entry.length > 192) throw new IOException("This key's entries are too long for the Sticky");
        final byte[] out = new byte[74 + entry.length];
        out[0] = 2;
        System.arraycopy(id, 0, out, 1, 8);
        System.arraycopy(a.first, 0, out, 9, 32);
        System.arraycopy(a.second, 0, out, 41, 32);
        out[73] = (byte) entry.length;
        System.arraycopy(entry, 0, out, 74, entry.length);
        return out;
    }
}

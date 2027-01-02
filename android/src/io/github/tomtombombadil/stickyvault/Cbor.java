package io.github.tomtombombadil.stickyvault;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

/** The part of CBOR (RFC 8949) that FIDO2 uses. Numbers are Long, maps keep their order. */
final class Cbor {
    private final byte[] in;
    private int at;

    private Cbor(byte[] in, int at) {
        this.in = in;
        this.at = at;
    }

    /** Pairs: key, value, key, value... in the order FIDO2 wants (shorter keys first). */
    static Map<Object, Object> map(Object... pairs) {
        final Map<Object, Object> m = new LinkedHashMap<>();
        for (int i = 0; i < pairs.length; i += 2) m.put(pairs[i], pairs[i + 1]);
        return m;
    }

    static byte[] encode(Object o) {
        final ByteArrayOutputStream out = new ByteArrayOutputStream();
        write(out, o);
        return out.toByteArray();
    }

    private static void head(ByteArrayOutputStream out, int type, long n) {
        if (n < 24) out.write(type << 5 | (int) n);
        else if (n < 0x100) {
            out.write(type << 5 | 24);
            out.write((int) n);
        } else if (n < 0x10000) {
            out.write(type << 5 | 25);
            out.write((int) (n >> 8));
            out.write((int) n);
        } else throw new IllegalArgumentException("too big");
    }

    private static void write(ByteArrayOutputStream out, Object o) {
        if (o instanceof Integer || o instanceof Long) {
            final long n = ((Number) o).longValue();
            head(out, n < 0 ? 1 : 0, n < 0 ? -1 - n : n);
        } else if (o instanceof byte[]) {
            final byte[] b = (byte[]) o;
            head(out, 2, b.length);
            out.write(b, 0, b.length);
        } else if (o instanceof String) {
            final byte[] b = ((String) o).getBytes(StandardCharsets.UTF_8);
            head(out, 3, b.length);
            out.write(b, 0, b.length);
        } else if (o instanceof List) {
            head(out, 4, ((List<?>) o).size());
            for (Object x : (List<?>) o) write(out, x);
        } else if (o instanceof Map) {
            head(out, 5, ((Map<?, ?>) o).size());
            for (Map.Entry<?, ?> e : ((Map<?, ?>) o).entrySet()) {
                write(out, e.getKey());
                write(out, e.getValue());
            }
        } else if (o instanceof Boolean) out.write((Boolean) o ? 0xF5 : 0xF4);
        else throw new IllegalArgumentException("not for CBOR");
    }

    static Map<?, ?> decodeMap(byte[] in, int from) throws IOException {
        final Object o = new Cbor(in, from).read(0);
        if (!(o instanceof Map)) throw new IOException("The key's answer makes no sense");
        return (Map<?, ?>) o;
    }

    /** Where the value that starts at `from` ends. */
    static int skip(byte[] in, int from) throws IOException {
        final Cbor c = new Cbor(in, from);
        c.read(0);
        return c.at;
    }

    private int next() throws IOException {
        if (at >= in.length) throw new IOException("The key's answer is cut off");
        return in[at++] & 0xFF;
    }

    private Object read(int depth) throws IOException {
        if (depth > 8) throw new IOException("The key's answer makes no sense");
        final int b = next(), type = b >> 5, low = b & 31;
        if (type == 7) {
            if (low == 20 || low == 21) return low == 21;
            if (low == 22) return null;
            throw new IOException("The key's answer makes no sense");
        }
        long n = low;
        if (low >= 24) {
            if (low > 27) throw new IOException("The key's answer makes no sense");
            n = 0;
            for (int i = 0; i < 1 << (low - 24); i++) n = n << 8 | next();
        }
        if (type == 0) return n;
        if (type == 1) return -1 - n;
        if (n < 0 || n > in.length - at) throw new IOException("The key's answer is cut off");
        if (type == 2 || type == 3) {
            final byte[] part = java.util.Arrays.copyOfRange(in, at, at + (int) n);
            at += (int) n;
            return type == 2 ? part : new String(part, StandardCharsets.UTF_8);
        }
        if (type == 4) {
            final List<Object> list = new ArrayList<>();
            for (int i = 0; i < n; i++) list.add(read(depth + 1));
            return list;
        }
        if (type == 5) {
            final Map<Object, Object> map = new LinkedHashMap<>();
            for (int i = 0; i < n; i++) {
                final Object key = read(depth + 1);
                map.put(key, read(depth + 1));
            }
            return map;
        }
        throw new IOException("The key's answer makes no sense");
    }
}

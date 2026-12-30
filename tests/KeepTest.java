package app.vindu.runtime;

import java.security.GeneralSecurityException;
import java.security.KeyPair;
import java.security.KeyPairGenerator;
import java.util.Arrays;
import javax.crypto.KeyGenerator;
import javax.crypto.SecretKey;

/** Keep.java's sealing with keys of the PC's own: what is sealed opens again, is not to be read, and a changed one is refused. */
public final class KeepTest {
    private static void check(boolean good, String what) { if (!good) throw new AssertionError(what); }
    private static void refused(java.security.Key k, byte[] b, String what) {
        try { Keep.open(k, b); } catch (GeneralSecurityException e) { return; }
        throw new AssertionError(what + " was opened");
    }
    public static void main(String[] a) throws Exception {
        KeyGenerator g = KeyGenerator.getInstance("AES");
        g.init(128);
        SecretKey one = g.generateKey(), other = g.generateKey();
        KeyPairGenerator r = KeyPairGenerator.getInstance("RSA");
        r.initialize(2048);
        KeyPair pair = r.generateKeyPair();
        for (int n : new int[] {0, 1, 100, 60000}) {
            byte[] plain = new byte[n];
            Arrays.fill(plain, (byte) 'p');
            byte[] x = Keep.seal(one, plain), y = Keep.seal(pair.getPublic(), plain);
            check(Arrays.equals(Keep.open(one, x), plain) && Arrays.equals(Keep.open(pair.getPrivate(), y), plain), "opens again, " + n);
            check(x.length < n + 64 && y.length < n + 512, "how long it is");
            check(!new String(x, "ISO-8859-1").contains("pppppppp") && !new String(y, "ISO-8859-1").contains("pppppppp"), "is not to be read");
            check(!Arrays.equals(x, Keep.seal(one, plain)), "is another each time");
            refused(other, x, "with another key it");
            for (byte[] b : new byte[][] {x, y}) {
                b[b.length - 1] ^= 1;
                refused(b == x ? one : pair.getPrivate(), b, "a changed one");
                for (int k : new int[] {0, 1, 2, 5, b.length - 1}) refused(b == x ? one : pair.getPrivate(), Arrays.copyOf(b, k), "a part of it");
            }
        }
        System.out.println("Keep: right");
    }
}

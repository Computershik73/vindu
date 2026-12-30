package app.vindu.runtime;

import android.annotation.TargetApi;
import android.content.Context;
import android.os.Build;
import android.security.KeyPairGeneratorSpec;
import android.security.keystore.KeyGenParameterSpec;
import android.security.keystore.KeyProperties;
import java.math.BigInteger;
import java.nio.ByteBuffer;
import java.security.GeneralSecurityException;
import java.security.Key;
import java.security.KeyPairGenerator;
import java.security.KeyStore;
import java.security.PublicKey;
import java.security.SecureRandom;
import java.util.Arrays;
import java.util.Calendar;
import javax.crypto.Cipher;
import javax.crypto.KeyGenerator;
import javax.crypto.SecretKey;
import javax.crypto.spec.GCMParameterSpec;
import javax.crypto.spec.SecretKeySpec;
import javax.security.auth.x500.X500Principal;

/**
 * Seals what Windows keeps of an app's passwords (core/nt/vault.cpp) with a key in Android's key store, which belongs to this app alone and which
 * nobody gets out of there. Android 5 can keep only pairs of keys: there every sealing has a key of its own, and the pair seals that one.
 */
final class Keep {
    private static final String STORE = "AndroidKeyStore", ONE = "vindu-vault", PAIR = "vindu-vault-pair", GCM = "AES/GCM/NoPadding", RSA = "RSA/ECB/PKCS1Padding";
    private static final byte BY_ONE = 1, BY_PAIR = 2;  // the first byte says how: a phone may get a newer Android

    private Keep() {}

    static synchronized byte[] seal(Context c, byte[] plain) throws Exception {
        KeyStore s = KeyStore.getInstance(STORE);
        s.load(null);
        if (Build.VERSION.SDK_INT >= 23) {
            if (!s.containsAlias(ONE)) Newer.makeKey();
            return seal((SecretKey) s.getKey(ONE, null), plain);
        }
        if (!s.containsAlias(PAIR)) makePair(c);
        s.load(null);
        return seal(s.getCertificate(PAIR).getPublicKey(), plain);
    }
    static synchronized byte[] open(byte[] sealed) throws Exception {
        KeyStore s = KeyStore.getInstance(STORE);
        s.load(null);
        Key k = sealed.length == 0 ? null : s.getKey(sealed[0] == BY_PAIR ? PAIR : ONE, null);
        if (k == null) throw new GeneralSecurityException("the key is gone");
        return open(k, sealed);
    }

    // ---- the work itself, whosever the keys are (tests/KeepTest.java) ----

    static byte[] seal(SecretKey k, byte[] plain) throws GeneralSecurityException {  // 1, the length of what follows, what makes it another each time, the rest
        Cipher c = Cipher.getInstance(GCM);
        c.init(Cipher.ENCRYPT_MODE, k);
        byte[] iv = c.getIV(), b = c.doFinal(plain);
        return ByteBuffer.allocate(2 + iv.length + b.length).put(BY_ONE).put((byte) iv.length).put(iv).put(b).array();
    }
    static byte[] seal(PublicKey pair, byte[] plain) throws GeneralSecurityException {  // 2, the length of the sealed key (16 bits), it, what the key sealed
        byte[] raw = new byte[16];
        new SecureRandom().nextBytes(raw);
        Cipher c = Cipher.getInstance(RSA);
        c.init(Cipher.ENCRYPT_MODE, pair);
        byte[] key = c.doFinal(raw), b = seal(new SecretKeySpec(raw, "AES"), plain);
        Arrays.fill(raw, (byte) 0);
        return ByteBuffer.allocate(3 + key.length + b.length).put(BY_PAIR).putShort((short) key.length).put(key).put(b).array();
    }
    static byte[] open(Key k, byte[] sealed) throws GeneralSecurityException {
        try {
            ByteBuffer b = ByteBuffer.wrap(sealed);
            byte how = b.get();
            if (how == BY_PAIR) {
                byte[] key = new byte[b.getShort() & 0xFFFF], rest;
                b.get(key);
                b.get(rest = new byte[b.remaining()]);
                Cipher c = Cipher.getInstance(RSA);
                c.init(Cipher.DECRYPT_MODE, k);
                return open(new SecretKeySpec(c.doFinal(key), "AES"), rest);
            }
            if (how != BY_ONE) throw new GeneralSecurityException("sealed in a way that is not known");
            byte[] iv = new byte[b.get() & 0xFF];
            b.get(iv);
            Cipher c = Cipher.getInstance(GCM);
            c.init(Cipher.DECRYPT_MODE, k, new GCMParameterSpec(128, iv));
            return c.doFinal(sealed, b.position(), b.remaining());
        } catch (java.nio.BufferUnderflowException | IllegalArgumentException e) {
            throw new GeneralSecurityException("not whole", e);
        }
    }

    // ---- the keys ----

    @TargetApi(23)
    private static final class Newer {
        static void makeKey() throws GeneralSecurityException {
            KeyGenerator g = KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES, STORE);
            g.init(new KeyGenParameterSpec.Builder(ONE, KeyProperties.PURPOSE_ENCRYPT | KeyProperties.PURPOSE_DECRYPT)
                    .setBlockModes(KeyProperties.BLOCK_MODE_GCM).setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE).setKeySize(256).build());
            g.generateKey();
        }
    }
    @SuppressWarnings("deprecation")
    private static void makePair(Context c) throws GeneralSecurityException {
        Calendar from = Calendar.getInstance(), to = Calendar.getInstance();
        from.add(Calendar.DATE, -1);
        to.add(Calendar.YEAR, 50);
        KeyPairGenerator g = KeyPairGenerator.getInstance("RSA", STORE);
        g.initialize(new KeyPairGeneratorSpec.Builder(c).setAlias(PAIR).setSubject(new X500Principal("CN=Vindu")).setSerialNumber(BigInteger.ONE)
                .setStartDate(from.getTime()).setEndDate(to.getTime()).build());
        g.generateKeyPair();
    }
}

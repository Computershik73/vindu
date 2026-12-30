package app.vindu.convert;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.RandomAccessFile;
import java.math.BigInteger;
import java.security.GeneralSecurityException;
import java.security.KeyFactory;
import java.security.KeyPair;
import java.security.KeyPairGenerator;
import java.security.MessageDigest;
import java.security.PrivateKey;
import java.security.SecureRandom;
import java.security.Signature;
import java.security.cert.CertificateFactory;
import java.security.cert.X509Certificate;
import java.security.spec.PKCS8EncodedKeySpec;
import java.util.Arrays;

/**
 * Signs APKs where they are made, with a key that is made there too: Android's scheme 2 (7.0 and later) and, for what is
 * older, JAR signing. Only the platform's own cryptography is used.
 */
final class ApkSigner {
    final PrivateKey key;
    final byte[] certificate;
    private final byte[] publicKey, issuer;
    private final BigInteger serial;

    private ApkSigner(PrivateKey key, byte[] certificate) throws GeneralSecurityException {
        this.key = key;
        this.certificate = certificate;
        X509Certificate c = (X509Certificate) CertificateFactory.getInstance("X.509")
                .generateCertificate(new java.io.ByteArrayInputStream(certificate));
        publicKey = c.getPublicKey().getEncoded();
        issuer = c.getIssuerX500Principal().getEncoded();
        serial = c.getSerialNumber();
    }

    /**
     * The key kept in this file, or a new one. An app is updated only by an APK of the same key, so the file has to
     * outlive Vindu's own updates and go along when it is moved to another phone.
     */
    static ApkSigner open(File store) throws IOException, GeneralSecurityException {
        if (store.exists()) {
            byte[] all = readAll(store);
            int n = (all[0] & 255) << 8 | all[1] & 255;
            PrivateKey k = KeyFactory.getInstance("RSA").generatePrivate(new PKCS8EncodedKeySpec(Arrays.copyOfRange(all, 2, 2 + n)));
            return new ApkSigner(k, Arrays.copyOfRange(all, 2 + n, all.length));
        }
        KeyPairGenerator g = KeyPairGenerator.getInstance("RSA");
        g.initialize(2048);
        KeyPair pair = g.generateKeyPair();
        byte[] cert = selfSigned(pair), k = pair.getPrivate().getEncoded();
        File part = new File(store.getPath() + ".part");
        try (FileOutputStream f = new FileOutputStream(part)) {
            f.write(k.length >> 8);
            f.write(k.length);
            f.write(k);
            f.write(cert);
            f.getFD().sync();
        }
        if (!part.renameTo(store)) throw new IOException("the signing key cannot be kept in " + store);
        return new ApkSigner(pair.getPrivate(), cert);
    }

    private static byte[] readAll(File f) throws IOException {
        byte[] b = new byte[(int) f.length()];
        try (InputStream in = new FileInputStream(f)) {
            for (int at = 0, n; at < b.length; at += n) if ((n = in.read(b, at, b.length - at)) < 0) throw new IOException("short");
        }
        return b;
    }

    // ---- DER ----

    static byte[] join(byte[]... parts) {
        ByteArrayOutputStream o = new ByteArrayOutputStream();
        for (byte[] p : parts) o.write(p, 0, p.length);
        return o.toByteArray();
    }
    static byte[] der(int tag, byte[]... parts) {
        byte[] v = join(parts);
        ByteArrayOutputStream o = new ByteArrayOutputStream();
        o.write(tag);
        if (v.length < 128) {
            o.write(v.length);
        } else {
            int n = v.length > 0xFFFFFF ? 4 : v.length > 0xFFFF ? 3 : v.length > 0xFF ? 2 : 1;
            o.write(0x80 | n);
            while (n-- > 0) o.write(v.length >> 8 * n);
        }
        o.write(v, 0, v.length);
        return o.toByteArray();
    }
    private static byte[] oid(int... v) {
        ByteArrayOutputStream o = new ByteArrayOutputStream();
        o.write(v[0] * 40 + v[1]);
        for (int i = 2; i < v.length; i++) {
            for (int s = 28; s > 0; s -= 7) if (v[i] >> s != 0) o.write(0x80 | v[i] >> s & 0x7F);
            o.write(v[i] & 0x7F);
        }
        return der(6, o.toByteArray());
    }
    private static final byte[] NULL = {5, 0};
    private static byte[] algorithm(byte[] oid) { return der(0x30, oid, NULL); }
    private static final byte[] SHA256 = oid(2, 16, 840, 1, 101, 3, 4, 2, 1), RSA = oid(1, 2, 840, 113549, 1, 1, 1),
            SHA256_RSA = oid(1, 2, 840, 113549, 1, 1, 11), DATA = oid(1, 2, 840, 113549, 1, 7, 1),
            SIGNED_DATA = oid(1, 2, 840, 113549, 1, 7, 2);

    private static byte[] selfSigned(KeyPair pair) throws GeneralSecurityException {
        byte[] name = der(0x30, der(0x31, der(0x30, oid(2, 5, 4, 3), der(0x0C, "Vindu, this device".getBytes(java.nio.charset.StandardCharsets.UTF_8)))));
        byte[] from = "200101000000Z".getBytes(java.nio.charset.StandardCharsets.US_ASCII);
        byte[] to = "20750101000000Z".getBytes(java.nio.charset.StandardCharsets.US_ASCII);
        BigInteger serial = new BigInteger(63, new SecureRandom()).setBit(62);
        byte[] tbs = der(0x30, der(0xA0, der(2, new byte[] {2})), der(2, serial.toByteArray()), algorithm(SHA256_RSA), name,
                der(0x30, der(0x17, from), der(0x18, to)), name, pair.getPublic().getEncoded());
        Signature s = Signature.getInstance("SHA256withRSA");
        s.initSign(pair.getPrivate());
        s.update(tbs);
        return der(0x30, tbs, algorithm(SHA256_RSA), der(3, new byte[] {0}, s.sign()));
    }

    byte[] sign(byte[] data) throws GeneralSecurityException {
        Signature s = Signature.getInstance("SHA256withRSA");
        s.initSign(key);
        s.update(data);
        return s.sign();
    }

    /** CERT.RSA of JAR signing: PKCS #7 around the signature of CERT.SF. */
    byte[] pkcs7(byte[] sf) throws GeneralSecurityException {
        byte[] signer = der(0x30, der(2, new byte[] {1}), der(0x30, issuer, der(2, serial.toByteArray())), algorithm(SHA256),
                algorithm(RSA), der(4, sign(sf)));
        return der(0x30, SIGNED_DATA, der(0xA0, der(0x30, der(2, new byte[] {1}), der(0x31, algorithm(SHA256)), der(0x30, DATA),
                der(0xA0, certificate), der(0x31, signer))));
    }

    // ---- scheme 2 ----

    private static byte[] prefixed(byte[]... parts) {
        byte[] v = join(parts);
        return new Res.Out().u32(v.length).bytes(v).toByteArray();
    }

    /** Puts the signing block between the entries and the central directory of a finished ZIP. */
    void signV2(File apk, long directory, long end) throws IOException, GeneralSecurityException {
        final int algorithm = 0x0103, chunk = 1 << 20;  // RSASSA-PKCS1-v1_5 with SHA2-256
        try (RandomAccessFile f = new RandomAccessFile(apk, "rw")) {
            byte[] tail = new byte[(int) (f.length() - directory)];
            f.seek(directory);
            f.readFully(tail);
            int eocd = (int) (end - directory);
            MessageDigest all = MessageDigest.getInstance("SHA-256"), one = MessageDigest.getInstance("SHA-256");
            ByteArrayOutputStream digests = new ByteArrayOutputStream();
            int count = 0;
            byte[] buf = new byte[chunk];
            f.seek(0);
            for (long at = 0; at < directory; at += chunk) {
                int n = (int) Math.min(chunk, directory - at);
                f.readFully(buf, 0, n);
                digests.write(piece(one, buf, 0, n));
                count++;
            }
            // The directory, then the end record, whose word for where the directory is stands as before the block.
            for (int[] part : new int[][] {{0, eocd}, {eocd, tail.length}})
                for (int at = part[0]; at < part[1]; at += chunk) {
                    digests.write(piece(one, tail, at, Math.min(chunk, part[1] - at)));
                    count++;
                }
            all.update((byte) 0x5A);
            all.update(new Res.Out().u32(count).toByteArray());
            byte[] digest = all.digest(digests.toByteArray());

            byte[] alg = new Res.Out().u32(algorithm).toByteArray();
            byte[] data = join(prefixed(prefixed(alg, prefixed(digest))), prefixed(prefixed(certificate)), prefixed());
            byte[] signer = join(prefixed(data), prefixed(prefixed(alg, prefixed(sign(data)))), prefixed(publicKey));
            byte[] value = prefixed(prefixed(signer));
            long size = 8 + 4 + value.length + 8 + 16;
            byte[] block = new Res.Out().u64(size).u64(4 + value.length).u32(0x7109871A).bytes(value).u64(size)
                    .bytes("APK Sig Block 42".getBytes(java.nio.charset.StandardCharsets.US_ASCII)).toByteArray();
            f.seek(directory);
            f.write(block);
            int moved = (int) (directory + block.length);
            for (int i = 0; i < 4; i++) tail[eocd + 16 + i] = (byte) (moved >>> 8 * i);
            f.write(tail);
        }
    }

    private static byte[] piece(MessageDigest d, byte[] b, int at, int n) {
        d.update((byte) 0xA5);
        d.update(new Res.Out().u32(n).toByteArray());
        d.update(b, at, n);
        return d.digest();
    }
}

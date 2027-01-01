package app.vindu.convert;

import java.awt.Color;
import java.awt.Graphics2D;
import java.awt.RenderingHints;
import java.awt.image.BufferedImage;
import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;
import java.io.PrintStream;
import java.nio.file.Files;
import javax.imageio.ImageIO;

/**
 * The converter on a PC: java -jar vindu-convert.jar [-abi arm64-v8a] [-lang ru] [-packed] [-stub folder] -o folder app.appx...
 * -check: each APK is given to Google's apksig (apksigner.jar in the class path) and removed.
 */
public final class Cli {
    static final class Awt implements Converter.Painter {
        @Override public byte[] icon(byte[] png, int argb, int size) throws IOException {
            BufferedImage in = ImageIO.read(new ByteArrayInputStream(png)), out = new BufferedImage(size, size, BufferedImage.TYPE_INT_ARGB);
            if (in == null) throw new IOException("the logo is not a picture");
            Graphics2D g = out.createGraphics();
            g.setRenderingHint(RenderingHints.KEY_INTERPOLATION, RenderingHints.VALUE_INTERPOLATION_BICUBIC);
            if (argb != 0) {
                g.setColor(new Color(argb, true));
                g.fillRect(0, 0, size, size);
            }
            // An adaptive icon shows the middle two thirds of its picture; an ordinary one the whole.
            int side = argb != 0 ? size : size * 2 / 3;
            double k = Math.min((double) side / in.getWidth(), (double) side / in.getHeight());
            int w = (int) (in.getWidth() * k), h = (int) (in.getHeight() * k);
            g.drawImage(in, (size - w) / 2, (size - h) / 2, w, h, null);
            g.dispose();
            ByteArrayOutputStream o = new ByteArrayOutputStream();
            ImageIO.write(out, "png", o);
            return o.toByteArray();
        }
    }

    private static String verify(File apk) throws Exception {
        Class<?> c = Class.forName("com.android.apksig.ApkVerifier$Builder");
        Object b = c.getConstructor(File.class).newInstance(apk);
        c.getMethod("setMinCheckedPlatformVersion", int.class).invoke(b, 21);
        Object v = c.getMethod("build").invoke(b), r = v.getClass().getMethod("verify").invoke(v);
        boolean ok = (Boolean) r.getClass().getMethod("isVerified").invoke(r) && (Boolean) r.getClass().getMethod("isVerifiedUsingV1Scheme").invoke(r)
                && (Boolean) r.getClass().getMethod("isVerifiedUsingV2Scheme").invoke(r);
        return ok ? null : String.valueOf(r.getClass().getMethod("getErrors").invoke(r));
    }

    public static void main(String[] a) throws Exception {
        PrintStream log = new PrintStream(System.out, true, "UTF-8");
        Converter.Options o = new Converter.Options();
        o.painter = new Awt();
        File out = new File("."), stub = null;
        int bad = 0, n = 0, good = 0;
        boolean check = false;
        for (int i = 0; i < a.length; i++) {
            if (a[i].equals("-o")) out = new File(a[++i]);
            else if (a[i].equals("-abi")) o.abi = a[++i];
            else if (a[i].equals("-check")) check = true;
            else if (a[i].equals("-packed")) o.packed = true;
            else if (a[i].equals("-find")) {
                long t = System.nanoTime();
                PackageSearch s = new PackageSearch(java.util.Collections.singletonList(new File(a[++i])), 20000);
                for (File f : s.found) log.println(f);
                log.printf("%d found in %d ms%s%n", s.found.size(), (System.nanoTime() - t) / 1000000, s.complete ? "" : ", not all looked into");
            }
            else if (a[i].equals("-lang")) o.language = a[++i];
            else if (a[i].equals("-stub")) stub = new File(a[++i]);
            else {
                if (stub != null && o.stubDex == null) {
                    o.stubDex = Files.readAllBytes(new File(stub, "classes.dex").toPath());
                    o.stubLibrary = Files.readAllBytes(new File(stub, o.abi + ".so").toPath());
                }
                File in = new File(a[i]);
                n++;
                try {
                    File apk = new File(out, in.getName().replaceAll("\\.\\w+$", "") + ".apk");
                    long t = System.nanoTime();
                    Converter.Result r = Converter.convert(in, apk, new File(out, "vindu-signing.key"), out, o);
                    log.printf("ok\t%s\t%s\t%s%s\t%s (%d)\t%d KB\t%d ms%s%n", in.getName(), r.packageName, r.label, r.labelIsGuess ? " (guessed)" : "",
                            r.version, r.versionCode, apk.length() >> 10, (System.nanoTime() - t) / 1000000,
                            r.unknownCapabilities.isEmpty() ? "" : "\tno Android permission for " + r.unknownCapabilities);
                    good++;
                    if (check) {
                        String wrong = verify(apk);
                        apk.delete();
                        if (wrong != null) {
                            bad++;
                            log.printf("ERROR\t%s\tapksig: %s%n", in.getName(), wrong);
                        }
                    }
                } catch (AppxPackage.Unusable e) {
                    log.printf("no\t%s\t%s%n", in.getName(), e.getMessage());
                } catch (Exception e) {
                    bad++;
                    log.printf("ERROR\t%s\t%s%n", in.getName(), e);
                }
            }
        }
        log.printf("%d packages, %d made, %d refused, %d errors%n", n, good, n - good, bad);
        System.exit(bad > 0 ? 1 : 0);
    }
}

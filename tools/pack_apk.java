// Packs and signs MaiCord.apk and compiles its classes.dex (rules/android.txt), or signs an APK again with
// another key (tools/release/sign_android.ps1):
//
//   pack_apk LINKED DEX LIBRARY KEYSTORE PASSWORD OUT   the entries of aapt2's LINKED, classes.dex and the library
//   pack_apk --sign APK KEYSTORE PASSWORD OUT           APK's entries as they are, its old signature dropped
//   pack_apk --dex D8JAR PLATFORM OUT SOURCE...         OUT/classes.dex of the Java SOURCEs: javac (into OUT/classes)
//                                                       and D8JAR's D8, both in this process, against PLATFORM
//
// PASSWORD is pass:TEXT or env:NAME, as apksigner takes it; the keystore holds one P-256 EC key whose password is the
// keystore's (the debug key and the release key: tools/release/README.md).
//
// The layout: the linked entries in aapt2's order and compression (resources.arsc stored), classes.dex deflated, then
// lib/arm64-v8a/libmaicord.so stored with its data at 16 KiB, so the system maps it from the APK; every entry before it
// fits in that gap. A resource file's path becomes its index in the table's string pool, and .xml for a drawable
// (res/mipmap/ic_launcher.xml: 0.xml) but not for an XML resource (res/xml/locales.xml: 1): the central directory comes
// after the library, so each byte of a name there is a byte of the APK. Resources opens a resource file by the table's
// path, whatever it is; a drawable needs the .xml ending (ResourcesImpl.loadDrawableForCookie), Resources.getXml no
// ending (ResourcesImpl.loadXmlResourceParser). A stored entry starts at a multiple of 4 bytes (the library at 16 KiB)
// through an alignment extra field in its local header alone, as zipalign writes it; the central directory has no
// extra fields. No data descriptors, comments or timestamps (the DOS date 1980-01-01).
//
// The signature: APK Signature Scheme v2 alone, one signer with its CHUNKED_SHA256 digest and ECDSA with SHA-256.
// Android 13, the minimum, verifies v2 and v3 only; v3 adds the signer's SDK range (16 bytes) and a key rotation
// lineage, which an APK of a rotated key carries itself and which an installed v2 APK accepts. The signing block
// starts right after the library's data and holds the v2 pair alone: apksigner pads the data before the block to a
// multiple of 4096 and the block itself to one (the verity padding pair 0x42726577) for fs-verity, which no
// installer needs, about 4 KiB on average.
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.OutputStream;
import java.net.URL;
import java.net.URLClassLoader;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.security.KeyStore;
import java.security.MessageDigest;
import java.security.PrivateKey;
import java.security.Signature;
import java.security.cert.Certificate;
import java.security.interfaces.ECPrivateKey;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.Comparator;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.stream.Stream;
import java.util.zip.CRC32;
import java.util.zip.Deflater;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;
import javax.tools.ToolProvider;

final class PackApk {
    static final int PAGE = 16384;
    static final String LIBRARY = "lib/arm64-v8a/libmaicord.so";
    static final int ALIGNMENT_EXTRA = 0xD935;
    static final int V2_BLOCK = 0x7109871A;
    static final int ECDSA_SHA256 = 0x0201;
    static final byte[] MAGIC = "APK Sig Block 42".getBytes(StandardCharsets.US_ASCII);

    // The zip without its signature: the entries, the central directory and the end record.
    static final class Zip {
        final ByteArrayOutputStream entries = new ByteArrayOutputStream();
        final ByteArrayOutputStream central = new ByteArrayOutputStream();
        int count;
    }

    public static void main(String[] args) throws Exception {
        if (args.length >= 5 && args[0].equals("--dex")) {
            dex(args[1], args[2], Path.of(args[3]), Arrays.copyOfRange(args, 4, args.length));
        } else if (args.length == 6) {
            Zip zip = new Zip();
            try (ZipFile linked = new ZipFile(args[0])) {
                Map<String, String> paths = new HashMap<>();
                byte[] table = renamePaths(linked.getInputStream(linked.getEntry("resources.arsc")).readAllBytes(), paths);
                for (ZipEntry entry : Collections.list(linked.entries())) {
                    String name = entry.getName();
                    add(zip, paths.getOrDefault(name, name), name.equals("resources.arsc") ? table
                        : linked.getInputStream(entry).readAllBytes(), entry.getMethod() == ZipEntry.DEFLATED);
                }
            }
            add(zip, "classes.dex", Files.readAllBytes(Path.of(args[1])), true);
            add(zip, LIBRARY, Files.readAllBytes(Path.of(args[2])), false);
            byte[] entries = zip.entries.toByteArray(), central = zip.central.toByteArray();
            sign(entries, central, end(zip.count, central.length), args[3], args[4], args[5]);
        } else if (args.length == 5 && args[0].equals("--sign")) {
            ByteBuffer apk = ByteBuffer.wrap(Files.readAllBytes(Path.of(args[1]))).order(ByteOrder.LITTLE_ENDIAN);
            int end = apk.capacity() - 22;
            if (apk.getInt(end) != 0x06054B50) throw new IllegalArgumentException(args[1] + " has no end record");
            int central = apk.getInt(end + 16), start = central;
            if (central >= 32 && apk.slice(central - 16, 16).equals(ByteBuffer.wrap(MAGIC))) {
                start = central - (int) apk.getLong(central - 24) - 8;
            }
            byte[] bytes = apk.array();
            sign(Arrays.copyOfRange(bytes, 0, start), Arrays.copyOfRange(bytes, central, end),
                Arrays.copyOfRange(bytes, end, bytes.length), args[2], args[3], args[4]);
        } else {
            System.err.println("pack_apk LINKED DEX LIBRARY KEYSTORE PASSWORD OUT | --sign APK KEYSTORE PASSWORD OUT"
                + " | --dex D8JAR PLATFORM OUT SOURCE...");
            System.exit(2);
        }
    }

    // OUT/classes.dex of the adapter's SOURCES: javac into OUT/classes, emptied first (no class of a removed source
    // stays), then D8 of the build-tools' D8JAR, which the other modes do not need. -g:none: no line numbers and no
    // source file names in the dex. A Java stack trace then gives each frame's method and dex pc ("Unknown Source:pc",
    // ART's CreateStackTraceElement), which dexdump -d of this dex maps to the code.
    static void dex(String d8, String platform, Path out, String[] sources) throws Exception {
        Path classes = out.resolve("classes");
        if (Files.exists(classes)) {
            try (Stream<Path> old = Files.walk(classes)) {
                for (Path path : old.sorted(Comparator.reverseOrder()).toList()) Files.delete(path);
            }
        }
        List<String> javac = new ArrayList<>(List.of("--release", "17", "-g:none", "-classpath", platform, "-d",
            classes.toString()));
        javac.addAll(Arrays.asList(sources));
        if (ToolProvider.getSystemJavaCompiler().run(null, null, null, javac.toArray(String[]::new)) != 0) System.exit(1);
        List<String> dex = new ArrayList<>(List.of("--release", "--min-api", "33", "--lib", platform, "--output",
            out.toString()));
        try (Stream<Path> compiled = Files.walk(classes)) {
            compiled.map(Path::toString).filter(path -> path.endsWith(".class")).forEach(dex::add);
        }
        try (URLClassLoader loader = new URLClassLoader(new URL[] {Path.of(d8).toUri().toURL()})) {
            loader.loadClass("com.android.tools.r8.D8").getMethod("main", String[].class)
                .invoke(null, (Object) dex.toArray(String[]::new));
        }
    }

    // The resource table with each res/*.xml path of its global string pool renamed to <index>.xml, or <index> for an
    // XML resource (PATHS maps the old names to the new). The pool (ResStringPool: UTF-8, no styles, as aapt2 writes it)
    // follows the table's header.
    static byte[] renamePaths(byte[] table, Map<String, String> paths) {
        ByteBuffer in = ByteBuffer.wrap(table).order(ByteOrder.LITTLE_ENDIAN);
        int pool = in.getShort(2), poolBytes = in.getInt(pool + 4), count = in.getInt(pool + 8);
        int stringsStart = in.getInt(pool + 20);
        if (in.getShort(0) != 2 || in.getShort(pool) != 1 || in.getShort(pool + 2) != 28 || in.getInt(pool + 12) != 0
                || (in.getInt(pool + 16) & 0x100) == 0) {
            throw new IllegalArgumentException("resources.arsc has no UTF-8 string pool without styles first");
        }
        ByteArrayOutputStream strings = new ByteArrayOutputStream();
        ByteBuffer offsets = header(4 * count);
        for (int index = 0; index < count; index++) {
            int at = pool + stringsStart + in.getInt(pool + 28 + 4 * index);
            at += (table[at] & 0x80) != 0 ? 2 : 1;
            int bytes = table[at] & 0x7F;
            if ((table[at] & 0x80) != 0) bytes = bytes << 8 | table[++at] & 0xFF;
            String name = new String(table, at + 1, bytes, StandardCharsets.UTF_8);
            if (name.startsWith("res/") && name.endsWith(".xml")) {
                paths.put(name, Integer.toString(index, 36) + (name.startsWith("res/xml/") ? "" : ".xml"));
                name = paths.get(name);
            }
            byte[] value = name.getBytes(StandardCharsets.UTF_8);
            offsets.putInt(strings.size());
            int characters = name.length();
            if (characters > 0x7F) strings.write(0x80 | characters >> 8);
            strings.write(characters & 0xFF);
            if (value.length > 0x7F) strings.write(0x80 | value.length >> 8);
            strings.write(value.length & 0xFF);
            strings.writeBytes(value);
            strings.write(0);
        }
        while (strings.size() % 4 != 0) strings.write(0);
        int start = 28 + 4 * count, rewritten = start + strings.size();
        ByteBuffer out = header(table.length - poolBytes + rewritten);
        out.put(table, 0, pool + 28).put(offsets.array()).put(strings.toByteArray());
        out.put(table, pool + poolBytes, table.length - pool - poolBytes);
        out.putInt(4, out.capacity()).putInt(pool + 4, rewritten).putInt(pool + 16, in.getInt(pool + 16) & ~1)
            .putInt(pool + 20, start);
        return out.array();
    }

    // One entry: its local header and data, and its central directory record.
    static void add(Zip zip, String name, byte[] data, boolean deflate) {
        byte[] path = name.getBytes(StandardCharsets.UTF_8);
        CRC32 crc = new CRC32();
        crc.update(data);
        byte[] content = data;
        if (deflate) {
            Deflater deflater = new Deflater(Deflater.BEST_COMPRESSION, true);
            deflater.setInput(data);
            deflater.finish();
            ByteArrayOutputStream out = new ByteArrayOutputStream(data.length / 2 + 64);
            byte[] buffer = new byte[16384];
            while (!deflater.finished()) out.write(buffer, 0, deflater.deflate(buffer));
            deflater.end();
            content = out.toByteArray();
        }
        int offset = zip.entries.size(), alignment = name.equals(LIBRARY) ? PAGE : 4, extra = 0;
        if (!deflate && (offset + 30 + path.length) % alignment != 0) {
            extra = alignment - (offset + 30 + path.length) % alignment;
            while (extra < 6) extra += alignment;
        }
        ByteBuffer local = header(30 + path.length + extra);
        local.putInt(0x04034B50);
        common(local, deflate, crc.getValue(), content.length, data.length, path.length);
        local.putShort((short) extra).put(path);
        if (extra != 0) {
            local.putShort((short) ALIGNMENT_EXTRA).putShort((short) (extra - 4)).putShort((short) alignment);
        }
        zip.entries.writeBytes(local.array());
        zip.entries.writeBytes(content);

        ByteBuffer record = header(46 + path.length);
        record.putInt(0x02014B50).putShort((short) 20);
        common(record, deflate, crc.getValue(), content.length, data.length, path.length);
        record.putShort((short) 0).putShort((short) 0).putShort((short) 0).putShort((short) 0).putInt(0).putInt(offset);
        record.put(path);
        zip.central.writeBytes(record.array());
        zip.count++;
    }

    // The fields a local header and a central directory record share, from the version needed to the name's length.
    static void common(ByteBuffer header, boolean deflate, long crc, int compressed, int size, int name) {
        header.putShort((short) (deflate ? 20 : 10)).putShort((short) 0).putShort((short) (deflate ? 8 : 0));
        header.putShort((short) 0).putShort((short) 0x21).putInt((int) crc).putInt(compressed).putInt(size);
        header.putShort((short) name);
    }

    static byte[] end(int count, int centralBytes) {
        ByteBuffer end = header(22);
        end.putInt(0x06054B50).putShort((short) 0).putShort((short) 0).putShort((short) count).putShort((short) count);
        end.putInt(centralBytes).putInt(0).putShort((short) 0);
        return end.array();
    }

    static ByteBuffer header(int bytes) {
        return ByteBuffer.allocate(bytes).order(ByteOrder.LITTLE_ENDIAN);
    }

    // Writes ENTRIES, the signing block, CENTRAL and END (its central directory offset set) to OUT.
    static void sign(byte[] entries, byte[] central, byte[] end, String keystore, String password, String out)
            throws Exception {
        char[] secret = (password.startsWith("env:") ? System.getenv(password.substring(4))
            : password.startsWith("pass:") ? password.substring(5) : null).toCharArray();
        KeyStore store = KeyStore.getInstance(new File(keystore), secret);
        String alias = store.aliases().nextElement();
        PrivateKey key = (PrivateKey) store.getKey(alias, secret);
        if (!(key instanceof ECPrivateKey ec) || ec.getParams().getCurve().getField().getFieldSize() != 256) {
            throw new IllegalArgumentException(keystore + " does not hold a P-256 EC key");
        }
        Certificate certificate = store.getCertificate(alias);

        // The digest covers the entries, the central directory and the end record whose offset names the block.
        ByteBuffer digested = ByteBuffer.wrap(end.clone()).order(ByteOrder.LITTLE_ENDIAN);
        digested.putInt(16, entries.length);
        byte[] digest = digest(ByteBuffer.wrap(entries), ByteBuffer.wrap(central), digested);

        byte[] data = concat(prefixed(prefixed(concat(u32(ECDSA_SHA256), prefixed(digest)))),
            prefixed(prefixed(certificate.getEncoded())), prefixed(new byte[0]));
        Signature signature = Signature.getInstance("SHA256withECDSA");
        signature.initSign(key);
        signature.update(data);
        byte[] scheme = prefixed(prefixed(concat(prefixed(data),
            prefixed(prefixed(concat(u32(ECDSA_SHA256), prefixed(signature.sign())))),
            prefixed(certificate.getPublicKey().getEncoded()))));

        ByteBuffer block = header(8 + 12 + scheme.length + 8 + 16);
        long size = block.capacity() - 8;
        block.putLong(size).putLong(4 + scheme.length).putInt(V2_BLOCK).put(scheme).putLong(size).put(MAGIC);

        ByteBuffer record = ByteBuffer.wrap(end.clone()).order(ByteOrder.LITTLE_ENDIAN);
        record.putInt(16, entries.length + block.capacity());
        try (OutputStream apk = Files.newOutputStream(Path.of(out))) {
            apk.write(entries);
            apk.write(block.array());
            apk.write(central);
            apk.write(record.array());
        }
    }

    // CHUNKED_SHA256: each 1 MiB chunk of each section hashed with 0xA5 and its length, then the chunk digests with 0x5A
    // and their count.
    static byte[] digest(ByteBuffer... sections) throws Exception {
        MessageDigest sha = MessageDigest.getInstance("SHA-256");
        ByteArrayOutputStream chunks = new ByteArrayOutputStream();
        int count = 0;
        for (ByteBuffer section : sections) {
            while (section.hasRemaining()) {
                int bytes = Math.min(section.remaining(), 1 << 20);
                sha.update((byte) 0xA5);
                sha.update(u32(bytes));
                sha.update(section.slice(section.position(), bytes));
                section.position(section.position() + bytes);
                chunks.writeBytes(sha.digest());
                count++;
            }
        }
        sha.update((byte) 0x5A);
        sha.update(u32(count));
        sha.update(chunks.toByteArray());
        return sha.digest();
    }

    static byte[] u32(int value) {
        return header(4).putInt(value).array();
    }

    static byte[] prefixed(byte[] value) {
        return concat(u32(value.length), value);
    }

    static byte[] concat(byte[]... parts) {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        for (byte[] part : parts) out.writeBytes(part);
        return out.toByteArray();
    }
}

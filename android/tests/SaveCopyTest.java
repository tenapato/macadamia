// SPDX-License-Identifier: GPL-3.0-or-later
package io.github.tenapato.macadamia;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FilterOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.attribute.FileTime;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.Map;
import java.util.Random;
import java.util.TreeMap;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.Future;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.stream.Stream;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;
import java.util.zip.ZipOutputStream;

/**
 * Tests SaveCopy on a computer (saves.sh runs it): "damaged" the damaged files, "rest" everything else. With "copy" or "restore", a user folder, an ID
 * and a file it only does that, for saves that the runtime's own code made (saves_runtime.c).
 */
public class SaveCopyTest {
    private static final String ID = "CUSA00001", OTHER = "CUSA00002";
    private static Path tmp;
    private static int checks, folders;

    public static void main(String[] args) throws Exception {
        if (args.length == 4) {
            SaveCopy s = new SaveCopy(new File(args[1]), args[2]);
            if (args[0].equals("copy")) try (OutputStream out = Files.newOutputStream(Path.of(args[3]))) { s.write(out, "Test"); }
            else try (InputStream in = Files.newInputStream(Path.of(args[3]))) { s.restore(in); }
            return;
        }
        tmp = Files.createTempDirectory("saves");
        try {
            if (args[0].equals("damaged")) {
                damagedFiles();
            } else {
                roundTrip();
                noSaves();
                wrongFiles();
                leavingTheFolder();
                space();
                interruptions();
                changedWhileCopying();
            }
        } finally {
            SaveCopy.delete(tmp.toFile());
        }
        System.out.println("saves: " + checks + " checks passed (" + args[0] + ")");
    }

    // ---- the tests ----------------------------------------------------------------------------------

    private static void roundTrip() throws Exception {
        File user = user();
        fill(user, ID, 1);
        fill(user, OTHER, 2);
        write(user, "savedata/1/" + ID + ".quarantine/SAVE00-20260101-000000/data/x", "kept", 5000);
        write(user, "savedata/1/" + ID + "/SAVE00.sce_backup.tmp/data/x", "half", 5000);
        write(user, "gpu/cache", "x", 5000);
        Map<String, String> before = tree(user, ID), other = tree(user, OTHER);
        byte[] copy = copy(user, ID);
        before.keySet().removeIf(k -> k.contains(".sce_backup.tmp"));

        // A new installation: the user folder is not even there.
        File fresh = new File(user.getParentFile(), "user");
        restore(new SaveCopy(fresh, ID), copy);
        same(before, tree(fresh, ID), "round trip into a new installation");
        check(!new File(fresh, "save-restore/" + ID).exists(), "nothing is left behind");

        // Over other saves: exactly those of the copy, and nothing else is touched.
        write(user, "savedata/1/" + ID + "/SAVE99/later", "later", 9000);
        write(user, "savedata/1/" + ID + "/SAVE00/progress.bin", "changed", 9000);
        write(user, "savedata/7/" + ID + "/SAVE00/x", "another user", 9000);
        restore(new SaveCopy(user, ID), copy);
        same(before, tree(user, ID), "round trip over newer saves");
        same(other, tree(user, OTHER), "another game's saves");
        check(new File(user, "savedata/1/" + ID + ".quarantine/SAVE00-20260101-000000/data/x").isFile(), "the quarantine stays");
        check(new File(user, "gpu/cache").isFile(), "other files stay");
        same(before, tree(user(copy), ID), "a copy of a restore");

        SaveCopy.Contents c = new SaveCopy(user, ID).inspect(new ByteArrayInputStream(copy));
        check(c.title.equals("A game: ü™") && c.id.equals(ID) && c.newest() == 1700000009000L, "what inspect says");
        check(new SaveCopy(user, ID).lastSaved() == 1700000009000L, "when it saved last");
    }

    private static void noSaves() throws Exception {
        File user = user();
        check(new SaveCopy(user, ID).lastSaved() == 0, "no saves");
        problem("no saves yet", () -> copy(user, ID));
        fill(user, OTHER, 1);
        problem("no saves yet", () -> copy(user, ID));
        problem("does not know", () -> new SaveCopy(user, "../../x"));
    }

    /** Every cut and every changed byte is refused, or does not matter; the saves stay in both cases. */
    private static void damagedFiles() throws Exception {
        File from = user();
        fill(from, ID, 1);
        byte[] copy = copy(from, ID);
        Map<String, String> after = tree(from, ID);
        final int threads = 4;
        AtomicInteger refused = new AtomicInteger(), harmless = new AtomicInteger();
        ExecutorService pool = Executors.newFixedThreadPool(threads);
        List<Future<?>> parts = new ArrayList<>();
        for (int t = 0; t < threads; ++t) {
            final int first = t;
            File user = user();
            parts.add(pool.submit(() -> {
                fill(user, ID, 2);
                SaveCopy saves = new SaveCopy(user, ID);
                Map<String, String> before = tree(user, ID);
                for (int n = first; n * (1 + copy.length / 1500) < copy.length; n += threads) for (int kind = 0; kind < 2; ++kind) {
                    int i = n * (1 + copy.length / 1500);
                    byte[] bad = kind == 0 ? Arrays.copyOf(copy, i) : copy.clone();
                    if (kind == 1) bad[i] ^= 0x41;
                    try {
                        restore(saves, bad);
                        if (!after.equals(tree(user, ID))) throw new AssertionError("a damaged file was restored: " + kind + " at " + i);
                        harmless.incrementAndGet();   // zip fields that nobody reads, like the index at the end
                        fresh(user);
                        fill(user, ID, 2);
                    } catch (SaveCopy.Problem e) {
                        if (!before.equals(tree(user, ID))) throw new AssertionError("saves lost: " + kind + " at " + i);
                        refused.incrementAndGet();
                    }
                }
                return null;
            }));
        }
        pool.shutdown();
        for (Future<?> p : parts) p.get();
        check(refused.get() > 1000, "damaged files are refused (" + refused + ")");
        System.out.println("saves: " + refused + " damaged files refused, " + harmless + " with only unused bytes damaged restored exactly");
        File user = user();
        fill(user, ID, 2);
        Map<String, String> before = tree(user, ID);
        for (int size : new int[] {0, 1, 100, 100000}) {
            byte[] noise = new byte[size];
            new Random(size).nextBytes(noise);
            problem("not a copy", () -> restore(new SaveCopy(user, ID), noise));
        }
        same(before, tree(user, ID), "saves after files of noise");
    }

    private static void wrongFiles() throws Exception {
        File user = user(), from = user();
        fill(user, ID, 1);
        fill(from, OTHER, 2);
        Map<String, String> before = tree(user, ID);
        byte[] other = copy(from, OTHER);
        problem("another game: A game: ü™ (CUSA00002)", () -> restore(new SaveCopy(user, ID), other));
        problem("another game", () -> new SaveCopy(user, ID).inspect(new ByteArrayInputStream(other)));
        problem("not a copy", () -> restore(new SaveCopy(user, ID), zip("readme.txt", "hello")));
        problem("not a copy", () -> restore(new SaveCopy(user, ID), zip(SaveCopy.LIST, "hello")));
        problem("not a copy", () -> restore(new SaveCopy(user, ID), zip(SaveCopy.LIST, "\n")));
        problem("newer version", () -> restore(new SaveCopy(user, ID), zip(SaveCopy.LIST, "Macadamia saves 2\n")));
        String head = "Macadamia saves 1\ngame " + ID + "\n", file = "savedata/1/" + ID + "/S/x", hash = SaveCopy.hash(new ByteArrayInputStream("hello".getBytes()));
        String good = head + "file " + hash + " 5 1000 " + file + "\n";
        for (String list : new String[] {head, head + "file\n", head + "file x\n", head + "file " + hash + " five 1000 " + file + "\n", head + "file " + hash + " -5 1000 " + file + "\n",
                head + "file " + hash + " 99999999999999999999 1000 " + file + "\n", good + "file " + hash + " 5 1000 " + file + "\n", good + "link a b\n", "Macadamia saves 1\n"})
            problem("", () -> restore(new SaveCopy(user, ID), zip(SaveCopy.LIST, list, file, "hello")));
        problem("damaged", () -> restore(new SaveCopy(user, ID), zip(SaveCopy.LIST, good)));                                            // a file is missing
        problem("damaged", () -> restore(new SaveCopy(user, ID), zip(SaveCopy.LIST, good, file, "hello", file + "2", "hello")));       // one too many
        problem("damaged", () -> restore(new SaveCopy(user, ID), zip(SaveCopy.LIST, good, file, "hallo")));                           // another content
        problem("damaged", () -> restore(new SaveCopy(user, ID), zip(SaveCopy.LIST, good, file, "hello and a lot more")));            // larger than it says
        same(before, tree(user, ID), "saves after wrong files");
        restore(new SaveCopy(user, ID), zip(SaveCopy.LIST, good, file, "hello"));   // the same without a mistake
        check(tree(user, ID).size() == 1, "the file all of these are made from is good");
    }

    private static void leavingTheFolder() throws Exception {
        File user = user();
        fill(user, ID, 1);
        write(user, "../secret", "secret", 1);
        Map<String, String> before = tree(user.getParentFile(), "");
        String hash = SaveCopy.hash(new ByteArrayInputStream("hello".getBytes()));
        for (String path : new String[] {"../secret", "savedata/../../secret", "savedata/1/" + ID + "/../../../../secret", "/etc/secret", "savedata/1/" + OTHER + "/S/x", "savedata/x/" + ID + "/S/x",
                "savedata/../" + ID + "/S/x", "savedata/1/" + ID, "savedata/1/" + ID + "/", "savedata/1/" + ID + "//x", "savedata/1/" + ID + "/./x", "savedata/1/" + ID + "/S\\..\\x", "savedata/1/" + ID + "/S/\0x",
                "savedata/1/" + ID + ".quarantine/x", "savedata/1/" + ID + "x/S/x", "gpu/x", "save-restore/x", "savedata//" + ID + "/x"}) {
            String list = "Macadamia saves 1\ngame " + ID + "\nfile " + hash + " 5 1000 " + path + "\n";
            problem("damaged", () -> restore(new SaveCopy(user, ID), zip(SaveCopy.LIST, list, path, "hello")));
            String folder = "Macadamia saves 1\ngame " + ID + "\nfile " + hash + " 5 1000 savedata/1/" + ID + "/S/x\nfolder " + path + "\n";
            if (!path.equals("savedata/1/" + ID)) problem("damaged", () -> restore(new SaveCopy(user, ID), zip(SaveCopy.LIST, folder, "savedata/1/" + ID + "/S/x", "hello")));
        }
        same(before, tree(user.getParentFile(), ""), "files after paths that leave the folder");
    }

    private static void space() throws Exception {
        File from = user(), user = user();
        fill(from, ID, 1);
        fill(user, ID, 2);
        byte[] copy = copy(from, ID);
        Map<String, String> before = tree(user, ID);
        problem("not enough free space", () -> restore(new SaveCopy(user, ID) {
            @Override
            long free() {
                return 1000000;
            }
        }, copy));
        same(before, tree(user, ID), "saves when there is no space");
        // It looks like enough, and then something else fills it.
        for (int limit = 0; limit < 60000; limit += 7000) {
            final int most = limit;
            int[] written = {0};
            problem("free space ran out", () -> restore(new SaveCopy(user, ID) {
                @Override
                long free() {
                    return written[0] == 0 ? 1L << 30 : 0;
                }

                @Override
                OutputStream create(File f) throws IOException {
                    return new FilterOutputStream(super.create(f)) {
                        @Override
                        public void write(byte[] b, int at, int n) throws IOException {
                            written[0] += n;
                            if (written[0] > most) throw new IOException("No space left on device");
                            out.write(b, at, n);
                        }
                    };
                }
            }, copy));
            same(before, tree(user, ID), "saves when the space runs out");
            check(!new File(user, "save-restore/" + ID).exists(), "the space is free again");
        }
    }

    private static final class Death extends Error {}

    /** Stops a restore at each of its steps: as an error, as the end of the app, and as an error while it undoes an error. */
    private static void interruptions() throws Exception {
        File from = user();
        fill(from, ID, 1);
        write(from, "savedata/2/" + ID + "/SAVE00/second", "a second user", 9000);
        byte[] copy = copy(from, ID);
        Map<String, String> after = tree(from, ID);
        int backs = 0, forwards = 0;
        for (int had = 0; had < 2; ++had) for (int kind = 0; kind < 4; ++kind) for (int stop = 0; ; ++stop) {
            File user = user();
            if (had == 1) {
                fill(user, ID, 2);
                write(user, "savedata/3/" + ID + "/SAVE00/third", "a third user", 9000);
            }
            Map<String, String> before = tree(user, ID);
            final int at = stop, how = kind;
            int[] step = {0};
            boolean ended = false;
            try {
                restore(new SaveCopy(user, ID) {
                    @Override
                    void move(File a, File b) throws IOException {
                        int now = step[0]++;
                        if (how == 0 && now == at) throw new IOException("a failed rename");
                        if (how == 1 && now == at) throw new Death();
                        if (how == 2 && now >= at) throw new IOException("everything fails from here");
                        super.move(a, b);
                        if (how == 3 && now == at) throw new Death();
                    }
                }, copy);
                ended = true;
            } catch (IOException e) {
                if (how == 0) same(before, tree(user, ID), "saves after an error at step " + at);
            } catch (Death e) {
                check(how == 1 || how == 3, "the app ended");
            }
            if (ended) {
                same(after, tree(user, ID), "a restore without an error");
                check(stop >= 4, "the restore has steps");
                break;
            }
            // Before the next start there is nothing but the old saves or the new ones, also when recover() itself is stopped anywhere.
            for (int again = 0; ; ++again) {
                final int stopAgain = again;
                int[] count = {0};
                try {
                    new SaveCopy(user, ID) {
                        @Override
                        void move(File a, File b) throws IOException {
                            if (count[0]++ == 0 && stopAgain < 3) {
                                if (stopAgain == 1) super.move(a, b);
                                throw new Death();
                            }
                            super.move(a, b);
                        }
                    }.recover();
                    break;
                } catch (Death e) {
                    // again
                }
            }
            Map<String, String> now = tree(user, ID);
            if (now.equals(before)) ++backs;
            else if (now.equals(after)) ++forwards;
            else throw new AssertionError("a mixture: had " + had + " kind " + kind + " step " + stop + "\n" + now);
            check(!new File(user, "save-restore/" + ID).exists(), "nothing is left behind");
        }
        check(backs > 5 && forwards > 5, "both ends happen");
        System.out.println("saves: " + (backs + forwards) + " interrupted restores ended with the old saves (" + backs + ") or the new ones (" + forwards + "), never a mixture");
    }

    private static void changedWhileCopying() throws Exception {
        File user = user();
        fill(user, ID, 1);
        problem("changed while", () -> new SaveCopy(user, ID).write(new OutputStream() {
            @Override
            public void write(int b) throws IOException {
                SaveCopyTest.write(user, "savedata/1/" + ID + "/SAVE00/progress.bin", "changed", 9000);
            }
        }, "A game"));
    }

    // ---- tools ----------------------------------------------------------------------------------------

    private interface Try {
        void run() throws Exception;
    }

    private static void problem(String words, Try t) throws Exception {
        try {
            t.run();
        } catch (SaveCopy.Problem e) {
            check(e.getMessage().contains(words), "\"" + e.getMessage() + "\" has \"" + words + "\"");
            return;
        }
        throw new AssertionError("no problem, but expected: " + words);
    }

    private static void check(boolean good, String what) {
        if (!good) throw new AssertionError(what);
        ++checks;
    }

    private static void same(Map<String, String> a, Map<String, String> b, String what) {
        check(a.equals(b), what + "\nexpected " + a + "\nfound    " + b);
    }

    private static File user() throws IOException {
        File f = tmp.resolve("" + folders++).resolve("phone/user.old").toFile();
        Files.createDirectories(f.toPath());
        return f;
    }

    private static File user(byte[] copy) throws IOException {
        File f = user();
        restore(new SaveCopy(f, ID), copy);
        return f;
    }

    private static void fresh(File user) {
        SaveCopy.delete(user);
        user.mkdirs();
    }

    private static byte[] copy(File user, String id) throws IOException {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        new SaveCopy(user, id).write(out, "A game:\nü™");
        return out.toByteArray();
    }

    private static void restore(SaveCopy s, byte[] copy) throws IOException {
        s.restore(new ByteArrayInputStream(copy));
    }

    private static byte[] zip(String... files) throws IOException {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        try (ZipOutputStream z = new ZipOutputStream(out)) {
            for (int i = 0; i < files.length; i += 2) {
                z.putNextEntry(new ZipEntry(files[i]));
                z.write(files[i + 1].getBytes(StandardCharsets.UTF_8));
                z.closeEntry();
            }
        }
        return out.toByteArray();
    }

    private static void write(File user, String path, String text, long seconds) throws IOException {
        Path p = user.toPath().resolve(path);
        Files.createDirectories(p.getParent());
        Files.write(p, text.getBytes(StandardCharsets.UTF_8));
        Files.setLastModifiedTime(p, FileTime.fromMillis(1700000000000L + seconds));
    }

    /** Saves as the runtime writes them: the layout is that of runtime_savedata.c. */
    private static void fill(File user, String id, int seed) throws IOException {
        Random r = new Random(seed);
        String base = "savedata/1/" + id;
        for (String save : new String[] {"PROFILE", "SAVE00"}) {
            byte[] data = new byte[20000];
            r.nextBytes(data);
            write(user, base + "/" + save + "/progress.bin", new String(data, StandardCharsets.ISO_8859_1), 1000L * seed);
            write(user, base + "/" + save + "/sub folder/ñ.bin", "seed " + seed, 2000L * seed);
            write(user, base + "/" + save + "/empty.bin", "", 2000L * seed);
            Files.createDirectories(user.toPath().resolve(base + "/" + save + "/no files"));
            write(user, base + "/" + save + ".sce_sys/param.bin", "param " + seed + save, 9000);
            write(user, base + "/" + save + ".sce_sys/blocks", "96\n", 1000L * seed);
            write(user, base + "/" + save + ".sce_backup/data/progress.bin", "backup " + seed, 1000L * seed);
        }
        write(user, base + ".memory/memory.dat", "memory " + seed, 3000L * seed);
    }

    /** Every file of a game with its content and time, and every folder without files. */
    private static Map<String, String> tree(File user, String id) throws IOException {
        Map<String, String> out = new TreeMap<>();
        if (!user.exists()) return out;
        List<Path> all = new ArrayList<>();
        try (Stream<Path> s = Files.walk(user.toPath())) {
            s.forEach(all::add);
        }
        for (Path p : all) {
            String name = user.toPath().relativize(p).toString();
            if (!id.isEmpty() && !name.matches("savedata/[0-9]+/" + id + "(\\.memory)?(/.*)?")) continue;
            if (Files.isRegularFile(p)) out.put(name, SaveCopy.hash(p.toFile()) + " " + Files.getLastModifiedTime(p).toMillis());
            else if (p.toFile().list().length == 0) out.put(name, "folder");
        }
        return out;
    }
}

// SPDX-License-Identifier: GPL-3.0-or-later
package io.github.tenapato.macadamia;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.channels.FileChannel;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.StandardCopyOption;
import java.nio.file.StandardOpenOption;
import java.nio.file.attribute.FileTime;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;
import java.util.zip.ZipOutputStream;

/**
 * Copies the saves of one game to a file and puts them back. Nothing of Android in here: android/tests/saves.sh tests it on a computer.
 *
 * The runtime (cpp/runtime/runtime_savedata.c) keeps the saves of a game in user/savedata/(user number)/(ID), and its save memory in (ID).memory beside
 * it. The copy is a zip with those files, after a list of them (LIST). The list has each file's checksum, and its time: the game takes the newest save
 * for "Continue".
 *
 * A restore replaces all saves of the game. It must never lose them, also when the file is damaged, the space runs out or the app is stopped halfway.
 * So it works in user/save-restore/(ID), and only renames folders once everything is there and checked:
 *   incoming/   what was unpacked so far. Worth nothing after an interruption.
 *   ready/      the same, complete and checked. The saves of before are being moved to old/.
 *   placing/    the same, and all saves of before are in old/. The new ones are being moved to their place.
 * An error undoes the steps. After an interruption recover() goes on with them, before the game is started again.
 */
class SaveCopy {
    /** Something the player can be told as it is. */
    static final class Problem extends IOException {
        Problem(String message) {
            super(message);
        }
    }

    static final String LIST = "macadamia-saves.txt";
    private static final String HEAD = "Macadamia saves ", FORMAT = "1", ROOT = "savedata/";
    private static final int MAX_LIST = 16 << 20;
    private static final long SPARE = 16L << 20;   // free space that must be left
    private static final Object LOCK = new Object();

    static final class Item {
        final String path, hash;   // "savedata/1/CUSA00000/..."
        final long size, time;

        Item(String path, String hash, long size, long time) {
            this.path = path;
            this.hash = hash;
            this.size = size;
            this.time = time;
        }
    }

    /** What is in a copy. */
    static final class Contents {
        String id = "", title = "";
        long made;
        final Map<String, Item> files = new LinkedHashMap<>();
        final List<String> folders = new ArrayList<>();   // the empty ones

        long bytes() {
            long n = 0;
            for (Item i : files.values()) n += i.size;
            return n;
        }

        /** When the game saved last. */
        long newest() {
            long t = 0;
            for (Item i : files.values()) t = Math.max(t, i.time);
            return t;
        }
    }

    private final File user, saves, work, incoming, ready, placing, old;
    private final String id;

    /** user: the runtime's user folder. id: the name of the game's save folder. */
    SaveCopy(File user, String id) throws IOException {
        if (!id.matches("[A-Z]{4}[0-9]{5}")) throw new Problem("Macadamia does not know where this game keeps its saves.");
        this.user = user;
        this.id = id;
        saves = new File(user, "savedata");
        work = new File(user, "save-restore/" + id);
        incoming = new File(work, "incoming");
        ready = new File(work, "ready");
        placing = new File(work, "placing");
        old = new File(work, "old");
    }

    // ---- the saves that are there -----------------------------------------------------------------

    /** The folders of the saves, as "1/CUSA00000", below savedata or below one of the folders of a restore. */
    private List<String> tops(File below) {
        List<String> out = new ArrayList<>();
        String[] users = below.list();
        if (users == null) return out;
        Arrays.sort(users);
        for (String u : users) {
            if (!isUser(u)) continue;
            for (String name : new String[] {id, id + ".memory"}) if (exists(new File(below, u + "/" + name))) out.add(u + "/" + name);
        }
        return out;
    }

    private static boolean isUser(String name) {
        return name.matches("[0-9]{1,10}");
    }

    /** When the game saved last, 0 when it has no saves. */
    long lastSaved() throws IOException {
        synchronized (LOCK) {
            finish();
            return list(false).newest();
        }
    }

    private Contents list(boolean hashes) throws IOException {
        Contents c = new Contents();
        c.id = id;
        for (String top : tops(saves)) walk(new File(saves, top), ROOT + top, 0, hashes, c);
        return c;
    }

    private static void walk(File dir, String path, int depth, boolean hashes, Contents c) throws IOException {
        String[] names = dir.list();
        if (names == null) throw new IOException("cannot read " + dir);
        Arrays.sort(names);
        if (names.length == 0) c.folders.add(path);
        for (String name : names) {
            if (depth == 0 && (name.endsWith(".restore") || name.endsWith(".sce_backup.tmp"))) continue;   // the runtime was stopped while it made these
            File f = new File(dir, name);
            String p = path + "/" + name;
            if (!isSafe(p)) throw new IOException("a name that cannot be copied: " + p);
            if (Files.isDirectory(f.toPath(), LinkOption.NOFOLLOW_LINKS)) walk(f, p, depth + 1, hashes, c);
            else if (Files.isRegularFile(f.toPath(), LinkOption.NOFOLLOW_LINKS)) c.files.put(p, new Item(p, hashes ? hash(f) : "", f.length(), f.lastModified()));
            else throw new IOException("not a file: " + f);
        }
    }

    // ---- making a copy ----------------------------------------------------------------------------

    /** Writes the copy. The caller closes the stream. */
    Contents write(OutputStream to, String title) throws IOException {
        synchronized (LOCK) {
            finish();
            Contents c = list(true);
            if (c.files.isEmpty()) throw new Problem("This game has no saves yet.");
            c.title = title.replaceAll("\\p{Cntrl}", " ").trim();
            c.made = System.currentTimeMillis();
            StringBuilder s = new StringBuilder(HEAD).append(FORMAT).append("\ngame ").append(id).append("\ntitle ").append(c.title).append("\nmade ").append(c.made).append('\n');
            for (Item i : c.files.values()) s.append("file ").append(i.hash).append(' ').append(i.size).append(' ').append(i.time).append(' ').append(i.path).append('\n');
            for (String f : c.folders) s.append("folder ").append(f).append('\n');
            byte[] text = s.toString().getBytes(StandardCharsets.UTF_8);
            if (text.length > MAX_LIST) throw new IOException("too many files");
            ZipOutputStream zip = new ZipOutputStream(to, StandardCharsets.UTF_8);
            ZipEntry first = new ZipEntry(LIST);
            first.setTime(c.made);
            zip.putNextEntry(first);
            zip.write(text);
            zip.closeEntry();
            for (Item i : c.files.values()) {
                ZipEntry e = new ZipEntry(i.path);
                e.setTime(i.time);
                zip.putNextEntry(e);
                MessageDigest sha = sha256();
                long size;
                try (InputStream in = new FileInputStream(new File(user, i.path))) {
                    size = pump(in, zip, sha, Long.MAX_VALUE);
                }
                if (size != i.size || !hex(sha.digest()).equals(i.hash)) throw new Problem("The saves changed while they were copied. Try again when the game is closed.");
                zip.closeEntry();
            }
            zip.finish();
            zip.flush();
            return c;
        }
    }

    // ---- reading a copy ---------------------------------------------------------------------------

    private static Problem damaged() {
        return new Problem("The file is incomplete or damaged.");
    }

    /** Whether a path stays inside the saves. The list comes from outside the app. */
    private static boolean isSafe(String path) {
        if (path.length() > 1000) return false;
        for (int i = 0; i < path.length(); ++i) if (path.charAt(i) == '\\' || Character.isISOControl(path.charAt(i))) return false;
        for (String part : path.split("/", -1)) if (part.isEmpty() || part.equals(".") || part.equals("..")) return false;
        return true;
    }

    /** Whether a path is one of this game's: "savedata/1/(ID)" or "savedata/1/(ID).memory", and for a file something in it. */
    private static boolean belongs(String path, String id, boolean file) {
        String[] p = path.split("/", -1);
        return isSafe(path) && p.length >= (file ? 4 : 3) && path.startsWith(ROOT) && isUser(p[1]) && (p[2].equals(id) || p[2].equals(id + ".memory"));
    }

    /** Reads the list of a copy, for the question to the player. Throws a Problem when the file is not a copy of this game's saves. */
    Contents inspect(InputStream in) throws IOException {
        return readList(new ZipInputStream(in, StandardCharsets.UTF_8));
    }

    private Contents readList(ZipInputStream zip) throws IOException {
        byte[] text;
        try {
            ZipEntry e = zip.getNextEntry();
            if (e == null || !e.getName().equals(LIST)) throw new Problem("This is not a copy of saves made by Macadamia.");
            ByteArrayOutputStream b = new ByteArrayOutputStream();
            if (pump(guarded(zip), b, null, MAX_LIST) < 0) throw damaged();
            text = b.toByteArray();
        } catch (Problem e) {
            throw e;
        } catch (IOException | RuntimeException e) {
            throw damaged();
        }
        Contents c = new Contents();
        String[] lines = new String(text, StandardCharsets.UTF_8).split("\n");
        if (lines.length == 0 || !lines[0].startsWith(HEAD)) throw new Problem("This is not a copy of saves made by Macadamia.");
        if (!lines[0].equals(HEAD + FORMAT)) throw new Problem("This copy was made by a newer version of Macadamia. Update the app first.");
        try {
            for (int i = 1; i < lines.length; ++i) {
                String[] w = lines[i].split(" ", 2);
                switch (w[0]) {
                    case "game": c.id = w[1]; break;
                    case "title": c.title = w[1]; break;
                    case "made": c.made = Long.parseLong(w[1]); break;
                    case "folder": c.folders.add(w[1]); break;
                    case "file": {
                        String[] f = w[1].split(" ", 4);
                        Item item = new Item(f[3], f[0], Long.parseLong(f[1]), Long.parseLong(f[2]));
                        if (item.size < 0 || item.size > 1L << 40 || item.time < 0 || c.files.put(item.path, item) != null) throw damaged();
                        break;
                    }
                    default: throw damaged();
                }
            }
        } catch (RuntimeException e) {   // a line without what belongs in it
            throw damaged();
        }
        if (!c.id.equals(id)) throw new Problem("These are the saves of another game" + (c.title.isEmpty() ? "" : ": " + c.title) + " (" + c.id + "). This game's saves are " + id + ".");
        for (String p : c.files.keySet()) if (!belongs(p, id, true)) throw damaged();
        for (String p : c.folders) if (!belongs(p, id, false)) throw damaged();
        if (c.files.isEmpty()) throw damaged();
        return c;
    }

    // ---- restoring --------------------------------------------------------------------------------

    /** Replaces the game's saves by those of a copy. When it throws, the saves are the ones of before. */
    void restore(InputStream in) throws IOException {
        synchronized (LOCK) {
            finish();
            if (!incoming.mkdirs()) throw new IOException("cannot make " + incoming);
            List<String> placed;
            try {
                unpack(in);
                placed = tops(incoming);
                move(incoming, ready);
            } catch (IOException | RuntimeException e) {
                boolean full = !(e instanceof Problem) && free() < SPARE;
                cleanUp();
                if (full) throw new Problem("The free space ran out.");
                throw e;
            }
            try {
                swap();
            } catch (IOException e) {
                try {
                    undo(placed);
                } catch (IOException e2) {
                    e.addSuppressed(e2);
                    Problem p = new Problem("The restore stopped halfway. Nothing is lost: Macadamia finishes it when you open this page again.");
                    p.initCause(e);
                    throw p;
                }
                throw e;
            }
            cleanUp();
        }
    }

    private void unpack(InputStream in) throws IOException {
        ZipInputStream zip = new ZipInputStream(in, StandardCharsets.UTF_8);
        Contents c = readList(zip);
        long need = c.bytes() + 4096L * (c.files.size() + c.folders.size()) + SPARE, free = free();
        if (free < need) throw new Problem("There is not enough free space: it needs " + mb(need) + ", and " + mb(free) + " are free.");
        Set<String> missing = new HashSet<>(c.files.keySet());
        while (true) {
            ZipEntry e;
            try {
                e = zip.getNextEntry();
            } catch (IOException | RuntimeException x) {
                throw damaged();
            }
            if (e == null) break;
            Item i = c.files.get(e.getName());
            if (i == null || !missing.remove(i.path)) throw damaged();
            File to = new File(incoming, i.path.substring(ROOT.length()));
            makeDirs(to.getParentFile());
            MessageDigest sha = sha256();
            long size;
            try (OutputStream out = create(to)) {
                size = pump(guarded(zip), out, sha, i.size);
                out.flush();
                try {
                    Files.setLastModifiedTime(to.toPath(), FileTime.fromMillis(i.time));
                } catch (IOException ignored) {   // the saves are good without it, only their order may differ
                }
                if (out instanceof FileOutputStream) ((FileOutputStream) out).getFD().sync();
            }
            if (size != i.size || !hex(sha.digest()).equals(i.hash)) throw damaged();
        }
        if (!missing.isEmpty()) throw damaged();
        for (String f : c.folders) makeDirs(new File(incoming, f.substring(ROOT.length())));
        syncDirs(incoming);
    }

    /** From "ready" to the end, except for the clean-up. Can go on after an interruption at any point. */
    private void swap() throws IOException {
        if (exists(ready)) {
            for (String top : tops(saves)) move(new File(saves, top), new File(old, top));
            move(ready, placing);
        }
        for (String top : tops(placing)) move(new File(placing, top), new File(saves, top));
        delete(placing);   // first: without it, what is left in old/ is not needed any more
    }

    /** Back to the saves of before. When this fails too, everything is still there for recover(). */
    private void undo(List<String> placed) throws IOException {
        if (exists(placing)) {
            for (String top : placed) if (!exists(new File(placing, top))) move(new File(saves, top), new File(placing, top));
            move(placing, ready);
        }
        for (String top : tops(old)) move(new File(old, top), new File(saves, top));
        move(ready, incoming);
        cleanUp();
    }

    /** Ends a restore that was interrupted: with the new saves when they were complete, otherwise with those of before. Waits for one that is running. */
    void recover() throws IOException {
        synchronized (LOCK) {
            finish();
        }
    }

    private void finish() throws IOException {
        if (!exists(work)) return;
        if (exists(ready) || exists(placing)) swap();
        cleanUp();
        if (exists(work)) throw new IOException("cannot delete " + work);
    }

    private void cleanUp() {
        delete(work);
        //noinspection ResultOfMethodCallIgnored
        work.getParentFile().delete();   // unless another game's restore is in it
    }

    // ---- files (the tests replace some of these) ----------------------------------------------------

    long free() {
        return user.getUsableSpace();
    }

    OutputStream create(File f) throws IOException {
        if (!f.createNewFile()) throw damaged();   // two names that are one on this file system
        return new FileOutputStream(f);
    }

    void move(File from, File to) throws IOException {
        makeDirs(to.getParentFile());
        Files.move(from.toPath(), to.toPath(), StandardCopyOption.ATOMIC_MOVE);
        syncDir(to.getParentFile());
        syncDir(from.getParentFile());
    }

    private static void makeDirs(File dir) throws IOException {
        if (!dir.isDirectory() && !dir.mkdirs() && !dir.isDirectory()) throw new IOException("cannot make " + dir);
    }

    private static boolean exists(File f) {
        return Files.exists(f.toPath(), LinkOption.NOFOLLOW_LINKS);
    }

    static void delete(File f) {
        File[] kids = Files.isSymbolicLink(f.toPath()) ? null : f.listFiles();
        if (kids != null) for (File k : kids) delete(k);
        //noinspection ResultOfMethodCallIgnored
        f.delete();
    }

    private static void syncDirs(File dir) {
        File[] kids = dir.listFiles(File::isDirectory);
        if (kids != null) for (File k : kids) syncDirs(k);
        syncDir(dir);
    }

    /** So that an empty battery cannot undo a rename. Not every file system can do this. */
    private static void syncDir(File dir) {
        try (FileChannel c = FileChannel.open(dir.toPath(), StandardOpenOption.READ)) {
            c.force(true);
        } catch (IOException ignored) {
        }
    }

    /** A file in a copy that cannot be read is a damaged copy. */
    private static InputStream guarded(ZipInputStream zip) {
        return new InputStream() {
            @Override
            public int read() throws IOException {
                byte[] b = new byte[1];
                return read(b, 0, 1) < 0 ? -1 : b[0] & 0xff;
            }

            @Override
            public int read(byte[] b, int at, int size) throws IOException {
                try {
                    return zip.read(b, at, size);
                } catch (IOException | RuntimeException e) {
                    throw damaged();
                }
            }
        };
    }

    /** Copies a stream, and returns its size; -1 when it is larger than the limit. */
    private static long pump(InputStream in, OutputStream out, MessageDigest sha, long limit) throws IOException {
        byte[] b = new byte[1 << 16];
        long size = 0;
        for (int n; (n = in.read(b)) >= 0; ) {
            size += n;
            if (size > limit) return -1;
            out.write(b, 0, n);
            if (sha != null) sha.update(b, 0, n);
        }
        return size;
    }

    static String hash(File f) throws IOException {
        try (InputStream in = new FileInputStream(f)) {
            return hash(in);
        }
    }

    static String hash(InputStream in) throws IOException {
        MessageDigest sha = sha256();
        byte[] b = new byte[1 << 16];
        for (int n; (n = in.read(b)) >= 0; ) sha.update(b, 0, n);
        return hex(sha.digest());
    }

    private static MessageDigest sha256() {
        try {
            return MessageDigest.getInstance("SHA-256");
        } catch (NoSuchAlgorithmException e) {
            throw new IllegalStateException(e);
        }
    }

    private static String hex(byte[] b) {
        StringBuilder s = new StringBuilder();
        for (byte v : b) s.append(Character.forDigit(v >> 4 & 15, 16)).append(Character.forDigit(v & 15, 16));
        return s.toString();
    }

    private static String mb(long bytes) {
        return Math.max(0, bytes + 999999) / 1000000 + " MB";
    }
}

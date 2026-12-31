/*
    Qore Programming Language JNI Module

    Copyright (C) 2026 Qore Technologies, s.r.o.
*/

package org.qore.jni.test;

import java.io.IOException;
import java.io.InputStream;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.concurrent.Callable;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.FutureTask;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.function.BiConsumer;

import javax.tools.JavaCompiler;
import javax.tools.ToolProvider;

import org.qore.jni.QoreURLClassLoader;

//! Makes versions of a small library, and tells which version a class loader gives (qore#10412)
public class ClassOrderProbe {
    //! A class loader that delegates as the JDK's class loaders do
    private static final class PlainLoader extends ClassLoader {
        PlainLoader(ClassLoader parent) {
            super(parent);
        }
    }

    //! Writes one version of the library \a pkg below a directory
    /** \c Lib uses \c Part, which is only visible in its package, so the two only work together if one class loader
        defines both; \c LibDriver is a JDBC driver, and \c Provider is a service.  The
        resource \c lib.txt in the package has the version.
    */
    public static void writeLibrary(String dir, String pkg, String version) throws IOException {
        JavaCompiler compiler = ToolProvider.getSystemJavaCompiler();
        if (compiler == null) {
            throw new IOException("this Java has no compiler");
        }
        Path src = Path.of(dir + ".src", pkg);
        Path out = Path.of(dir);
        Files.createDirectories(src);
        Path res = out.resolve(pkg.replace('.', '/'));
        Files.createDirectories(res);
        Files.createDirectories(out.resolve("META-INF/services"));
        String head = "package " + pkg + ";\n";
        List<String> args = new ArrayList<>(List.of("-proc:none", "-nowarn", "-d", dir));
        args.add(write(src, "Lib", head + "public class Lib {\n"
            + "    public static String version() { return \"" + version + "\"; }\n"
            + "    public static String part() { return new Part().version; }\n"
            + "    public static Object make() { return new Lib(); }\n"
            + "    public static String take(Object o) { return ((Lib)o).version(); }\n"
            + "}\n"));
        args.add(write(src, "Part", head + "class Part {\n    final String version = \"" + version + "\";\n}\n"));
        args.add(write(src, "Service", head + "public interface Service {\n    String version();\n"
            + "    static String load() {\n"
            + "        StringBuilder sb = new StringBuilder();\n"
            + "        for (Service s : java.util.ServiceLoader.load(Service.class)) { sb.append(s.version()); }\n"
            + "        return sb.toString();\n    }\n}\n"));
        args.add(write(src, "Provider", head + "public class Provider implements Service {\n"
            + "    public String version() { return \"" + version + "\"; }\n}\n"));
        args.add(write(src, "LibDriver", head + "import java.sql.*;\n"
            + "public class LibDriver implements Driver {\n"
            + "    static {\n        try {\n            DriverManager.registerDriver(new LibDriver());\n        "
            + "} catch (SQLException e) {\n            throw new ExceptionInInitializerError(e);\n        }\n    }\n"
            + "    public boolean acceptsURL(String url) { return url.equals(\"jdbc:" + pkg + "\"); }\n"
            + "    public Connection connect(String url, java.util.Properties p) throws SQLException {\n"
            + "        if (acceptsURL(url)) { throw new SQLException(\"connected with " + version + "\"); }\n"
            + "        return null;\n    }\n"
            + "    public DriverPropertyInfo[] getPropertyInfo(String url, java.util.Properties p) {\n"
            + "        return new DriverPropertyInfo[0];\n    }\n"
            + "    public int getMajorVersion() { return 1; }\n    public int getMinorVersion() { return 0; }\n"
            + "    public boolean jdbcCompliant() { return false; }\n"
            + "    public java.util.logging.Logger getParentLogger() { return null; }\n}\n"));
        if (compiler.run(null, null, null, args.toArray(new String[0])) != 0) {
            throw new IOException("cannot compile the library");
        }
        Files.writeString(res.resolve("lib.txt"), version);
        Files.writeString(out.resolve("META-INF/services").resolve(pkg + ".Service"), pkg + ".Provider\n");
    }

    private static String write(Path dir, String name, String text) throws IOException {
        return Files.writeString(dir.resolve(name + ".java"), text).toString();
    }

    //! Returns what a class loader gives for the library, or the class name of the error
    /** @param loader the class loader
        @param pkg the package of the library
        @param what "version" (loads \c Lib), "part" (loads \c Part from \c Lib), "resource", "resources" (all versions
        in their order), "stream" (the resource as a stream) or "service" (with the class loader as the thread's)
    */
    public static String get(ClassLoader loader, String pkg, String what) {
        String txt = pkg.replace('.', '/') + "/lib.txt";
        try {
            switch (what) {
                case "version":
                case "part":
                    return (String)Class.forName(pkg + ".Lib", true, loader).getMethod(what).invoke(null);
                case "resource":
                    return read(loader.getResource(txt));
                case "stream":
                    try (InputStream in = loader.getResourceAsStream(txt)) {
                        return new String(in.readAllBytes(), StandardCharsets.UTF_8);
                    }
                case "resources": {
                    List<String> rv = new ArrayList<>();
                    for (URL url : Collections.list(loader.getResources(txt))) {
                        rv.add(read(url));
                    }
                    return String.join(",", rv);
                }
                case "service":
                    return withContext(loader, () ->
                        (String)Class.forName(pkg + ".Service", true, loader).getMethod("load").invoke(null));
                default:
                    throw new IllegalArgumentException(what);
            }
        } catch (Throwable e) {
            Throwable t = e instanceof java.lang.reflect.InvocationTargetException ? e.getCause() : e;
            return t.getClass().getSimpleName();
        }
    }

    private static <T> T withContext(ClassLoader loader, Callable<T> code) throws Exception {
        Thread thread = Thread.currentThread();
        ClassLoader old = thread.getContextClassLoader();
        thread.setContextClassLoader(loader);
        try {
            return code.call();
        } finally {
            thread.setContextClassLoader(old);
        }
    }

    private static String read(URL url) throws IOException {
        if (url == null) {
            return "missing";
        }
        java.net.URLConnection connection = url.openConnection();
        connection.setUseCaches(false);
        try (InputStream in = connection.getInputStream()) {
            return new String(in.readAllBytes(), StandardCharsets.UTF_8);
        }
    }

    //! Returns "Lib Part resource stream", the versions of each that a class loader gives
    public static String all(ClassLoader loader, String pkg) {
        return get(loader, pkg, "version") + " " + get(loader, pkg, "part") + " " + get(loader, pkg, "resource") + " "
            + get(loader, pkg, "stream");
    }

    //! Gives an object of the library of one class loader to that of another; returns the version or the error
    public static String pass(ClassLoader from, ClassLoader to, String pkg) {
        try {
            Object o = Class.forName(pkg + ".Lib", true, from).getMethod("make").invoke(null);
            return (String)Class.forName(pkg + ".Lib", true, to).getMethod("take", Object.class).invoke(null, o);
        } catch (java.lang.reflect.InvocationTargetException e) {
            return e.getCause().getClass().getSimpleName();
        } catch (Throwable e) {
            return e.getClass().getSimpleName();
        }
    }

    //! Returns a child class loader that is not a QoreURLClassLoader
    public static ClassLoader plainChild(ClassLoader parent) {
        return new PlainLoader(parent);
    }

    private static final long WAIT = 60;

    private static void await(CountDownLatch latch, String what) {
        try {
            if (!latch.await(WAIT, TimeUnit.SECONDS)) {
                throw new IllegalStateException("no " + what + " in " + WAIT + " seconds");
            }
        } catch (InterruptedException e) {
            throw new IllegalStateException(e);
        }
    }

    //! Makes a lookup that overlaps the addition of the library to a parent; returns what it gives and a later "part"
    /** The lookup stops when it has found no reason to prefer the own classpath, before it asks the parent.

        @param loader has the library already
        @param parent gets it
        @param path the library for \a parent
        @param pkg the package
        @param what as for get(), or "child" for \c Lib by a child class loader of the JDK's kind, or "loaded" for the
        version of \c Lib that checkLoadedClass() returns when \a parent has loaded it, or "none"
        @param state the addition: "running": it has begun before the lookup, and ends while that stops; "whole": all
        of it is made while the lookup stops; "unfinished": it begins while the lookup stops, and its URL has been added
        when the lookup goes on, but it ends only when the lookup has noticed it (the lookup then waits for its end)
        or has ended
    */
    public static String getWhileAdding(QoreURLClassLoader loader, QoreURLClassLoader parent, String path, String pkg,
            String what, String state) throws Exception {
        java.lang.reflect.Field field = QoreURLClassLoader.class.getDeclaredField("entryStepHook");
        field.setAccessible(true);
        CountDownLatch begun = new CountDownLatch(1);
        CountDownLatch stopped = new CountDownLatch(1);
        CountDownLatch added = new CountDownLatch(1);
        CountDownLatch looked = new CountDownLatch(1);
        boolean running = state.equals("running");
        boolean unfinished = state.equals("unfinished");
        AtomicBoolean first = new AtomicBoolean(true);
        FutureTask<String> addition = new FutureTask<>(() -> {
            parent.addPath(path);
            return "added";
        });
        BiConsumer<QoreURLClassLoader, String> hook = (cl, at) -> {
            if (cl == parent && running && at.equals("before-add")) {
                begun.countDown();
                await(stopped, "lookup");
            } else if (cl == parent && running && at.equals("after-add")) {
                added.countDown();
            } else if (cl == parent && unfinished && at.equals("url-added")) {
                added.countDown();
                await(looked, "end of the lookup");
            } else if (cl == loader && at.equals("overlap")) {
                looked.countDown();
            } else if (cl == loader && at.equals("parent-lookup") && first.compareAndSet(true, false)) {
                stopped.countDown();
                if (unfinished) {
                    new Thread(addition).start();
                    await(added, "added URL");
                } else if (running) {
                    await(added, "addition");
                } else {
                    addition.run();
                }
                if (what.equals("loaded")) {
                    get(parent, pkg, "version");
                }
            }
        };
        field.set(null, hook);
        try {
            if (running) {
                new Thread(addition).start();
                await(begun, "beginning");
            }
            String rv;
            switch (what) {
                case "child":
                    rv = get(plainChild(loader), pkg, "version");
                    break;
                case "loaded": {
                    Class<?> c = loader.checkLoadedClass(pkg + ".Lib");
                    rv = c == null ? "none" : (String)c.getMethod("version").invoke(null);
                    break;
                }
                default:
                    rv = get(loader, pkg, what);
            }
            looked.countDown();
            if (first.get()) {
                return "the lookup did not stop";
            }
            addition.get(WAIT, TimeUnit.SECONDS);
            return rv + " " + get(loader, pkg, "part");
        } finally {
            looked.countDown();
            field.set(null, null);
        }
    }

    //! Several threads load the library while its path is added to a parent; returns their different results
    /** The threads start together with the addition; each one loads the classes of the library in another order.
    */
    public static String loadWhileAdding(QoreURLClassLoader loader, QoreURLClassLoader parent, String path, String pkg)
            throws Exception {
        String[] names = {"Lib", "Part", "Service", "Provider"};
        CountDownLatch start = new CountDownLatch(1);
        List<FutureTask<String>> tasks = new ArrayList<>();
        for (int i = 0; i < names.length; ++i) {
            int first = i;
            FutureTask<String> task = new FutureTask<>(() -> {
                start.await();
                StringBuilder sb = new StringBuilder();
                for (int j = 0; j < names.length; ++j) {
                    Class<?> c = Class.forName(pkg + "." + names[(first + j) % names.length], true, loader);
                    sb.append(c.getClassLoader() == loader ? "own" : "parent");
                }
                return sb.toString();
            });
            tasks.add(task);
            new Thread(task).start();
        }
        start.countDown();
        parent.addPath(path);
        java.util.TreeSet<String> rv = new java.util.TreeSet<>();
        for (FutureTask<String> task : tasks) {
            rv.add(task.get());
        }
        return String.join(" ", rv);
    }
}

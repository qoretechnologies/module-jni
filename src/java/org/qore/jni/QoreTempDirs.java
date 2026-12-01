/* -*- mode: java; indent-tabs-mode: nil -*- */
/*
    QoreTempDirs.java

    Qore Programming Language JNI Module

    Copyright (C) 2026 Qore Technologies, s.r.o.

    This library is free software; you can redistribute it and/or
    modify it under the terms of the GNU Lesser General Public
    License as published by the Free Software Foundation; either
    version 2.1 of the License, or (at your option) any later version.

    This library is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
    Lesser General Public License for more details.

    You should have received a copy of the GNU Lesser General Public
    License along with this library; if not, write to the Free Software
    Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
*/

package org.qore.jni;

import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.Path;
import java.nio.file.attribute.FileAttribute;
import java.util.HashSet;
import java.util.Set;
import java.util.concurrent.Callable;

//! The temporary directories of operations in progress, which the JVM's exit removes (qore#7172)
/** A class of the module, defined once per process, so that one shutdown hook serves every Program and every copy of
    a class that uses it (such as the Kotlin compiler, whose JAR a Program can load itself).  The hook's thread has no
    context class loader and inherits no thread-local values, so it keeps no Program's classes reachable.

    A directory is created and registered with createDirectory(), changed only through write(), and removed with
    release().  Code that writes a directory itself (a compiler) does it between beginExternalWrite() and
    endExternalWrite().  Once the JVM's exit has started, the hook waits for such steps to end (for a bounded time),
    removes the directories that are still registered, and no directory can be created or changed any more:
    createDirectory(), write() and beginExternalWrite() raise an IOException, so an operation that continues during the
    exit cannot create a tree again after the final cleanup.  The hook waits for no other part of an operation: it only
    takes the lock that each single change of the filesystem holds.

    A process killed with SIGKILL still leaves its directories.
*/
public final class QoreTempDirs {
    //! the lock of the registry and of every change of a registered directory
    private static final Object lock = new Object();
    //! the directories of the operations in progress
    private static final Set<Path> live = new HashSet<>();
    //! true once the JVM's exit has removed the directories
    private static boolean exiting;
    //! true once the hook is registered (or cannot be)
    private static boolean hookRegistered;
    //! the number of operations whose own code is writing a registered directory (see beginExternalWrite())
    private static int externalWriters;
    //! the longest time that the JVM's exit waits for such operations before it removes the directories
    private static final long EXTERNAL_WRITE_WAIT_MS = 10000;

    private QoreTempDirs() {
    }

    //! Creates and registers a temporary directory
    /** @param prefix the prefix of the name of the directory
        @param attrs the attributes of the directory

        @return the new directory

        @throws IOException if it cannot be created, or if the JVM's exit has started
    */
    public static Path createDirectory(String prefix, FileAttribute<?>... attrs) throws IOException {
        synchronized (lock) {
            checkNotExiting();
            // refuses, with nothing created, if the JVM's exit has started
            registerHook();
            Path dir = Files.createTempDirectory(prefix, attrs);
            live.add(dir);
            return dir;
        }
    }

    //! Changes a registered directory with \a action, which must only change files below \a dir
    /** The change is made under the lock that the JVM's exit takes to remove the directories, so it is made either
        completely before their removal or not at all.

        @throws IOException if \a dir is not registered (any more), if the JVM's exit has started, or if \a action
        raises it
    */
    public static <T> T write(Path dir, Callable<T> action) throws IOException {
        synchronized (lock) {
            checkNotExiting();
            if (!live.contains(dir)) {
                throw new IOException("temporary directory " + dir + " has been removed");
            }
            try {
                return action.call();
            } catch (IOException | RuntimeException e) {
                throw e;
            } catch (Exception e) {
                throw new IOException(e);
            }
        }
    }

    //! Starts a step in which code that cannot go through write() (such as a compiler) writes a registered directory
    /** The JVM's exit waits for such steps to end, for EXTERNAL_WRITE_WAIT_MS at the most, before it removes the
        directories, so that their writes are not made after the removal; once the exit has started, no step can start.
        Each call that returns must be followed by one call of endExternalWrite().

        @throws IOException if the JVM's exit has started
    */
    public static void beginExternalWrite() throws IOException {
        synchronized (lock) {
            checkNotExiting();
            ++externalWriters;
        }
    }

    //! Ends a step started with beginExternalWrite()
    public static void endExternalWrite() {
        synchronized (lock) {
            if (externalWriters > 0) {
                --externalWriters;
            }
            lock.notifyAll();
        }
    }

    //! Removes and deregisters a directory; never throws
    public static void release(Path dir) {
        if (dir == null) {
            return;
        }
        synchronized (lock) {
            live.remove(dir);
            deleteTree(dir);
        }
    }

    //! Raises an IOException once the JVM's exit has started
    private static void checkNotExiting() throws IOException {
        if (exiting) {
            throw new IOException("the JVM is exiting");
        }
    }

    //! Registers the hook that removes the directories at the JVM's exit, once
    /** @throws IOException if the JVM's exit has started already: then no directory can be removed at the exit, so
        none is created (the state is that of an exit that has removed the directories)
    */
    private static void registerHook() throws IOException {
        if (hookRegistered) {
            return;
        }
        // no context class loader and no inherited thread-local values (such as the class loader of the Program of
        // the caller), so that the hook keeps nothing of the caller reachable
        Thread hook = new Thread(null, QoreTempDirs::removeAtExit, "qore-temp-dirs-cleanup", 0, false);
        hook.setContextClassLoader(null);
        try {
            Runtime.getRuntime().addShutdownHook(hook);
        } catch (IllegalStateException e) {
            // the JVM is exiting already
            exiting = true;
            throw new IOException("the JVM is exiting");
        } catch (SecurityException e) {
            // no hook can be registered: an operation removes its directory itself when it ends, as before
        }
        hookRegistered = true;
    }

    //! Removes the registered directories when the JVM exits; no directory can be created or changed after it
    private static void removeAtExit() {
        synchronized (lock) {
            exiting = true;
            // the steps that write a directory with code of their own end before the removal, within a bound, so
            // that their writes do not create a directory again after it (see beginExternalWrite())
            long deadline = System.currentTimeMillis() + EXTERNAL_WRITE_WAIT_MS;
            while (externalWriters > 0) {
                long left = deadline - System.currentTimeMillis();
                if (left <= 0) {
                    break;
                }
                try {
                    lock.wait(left);
                } catch (InterruptedException e) {
                    break;
                }
            }
            for (Path dir : live) {
                deleteTree(dir);
            }
            live.clear();
        }
    }

    //! Deletes what it can of a file or directory, without following links; never throws
    public static void deleteTree(Path path) {
        try {
            if (Files.isDirectory(path, LinkOption.NOFOLLOW_LINKS)) {
                try (java.nio.file.DirectoryStream<Path> entries = Files.newDirectoryStream(path)) {
                    for (Path entry : entries) {
                        deleteTree(entry);
                    }
                }
            }
        } catch (IOException | RuntimeException | Error e) {
            // the directory is still tried below
        }
        try {
            Files.deleteIfExists(path);
        } catch (IOException | RuntimeException | Error e) {
            // nothing more can be done for this path
        }
    }
}

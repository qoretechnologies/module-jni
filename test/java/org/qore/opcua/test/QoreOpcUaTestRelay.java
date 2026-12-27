/*  QoreOpcUaTestRelay.java Copyright 2026 Qore Technologies, s.r.o.

    A TCP relay on the loopback interface in front of a test server, as a tunnel or a port forward is. It counts its
    connections, so that a test sees which address a client uses.

    This is test infrastructure; it is not part of the shipped module.
*/

package org.qore.opcua.test;

import java.io.IOException;
import java.net.InetAddress;
import java.net.ServerSocket;
import java.net.Socket;
import java.util.HashSet;
import java.util.Set;

/** Relays the connections to an address to a port of 127.0.0.1. */
public class QoreOpcUaTestRelay implements AutoCloseable {
    private final ServerSocket listener;
    private final int targetPort;
    // the open sockets of the relayed connections; guarded by this
    private final Set<Socket> sockets = new HashSet<>();
    // the number of accepted connections; guarded by this
    private int connections;
    // set by close(); guarded by this
    private boolean closed;

    /** Starts the relay.

        @param address the loopback address to listen on
        @param port the port to listen on; 0 lets the OS choose a free port
        @param targetPort the port of 127.0.0.1 that the connections are relayed to
    */
    public QoreOpcUaTestRelay(String address, int port, int targetPort) throws IOException {
        InetAddress bind = InetAddress.getByName(address);
        if (!bind.isLoopbackAddress()) {
            throw new IllegalArgumentException(address + " is not a loopback address");
        }
        this.targetPort = targetPort;
        listener = new ServerSocket(port, 50, bind);
        start(this::accept);
    }

    /** Returns the port that the relay listens on. */
    public int getPort() {
        return listener.getLocalPort();
    }

    /** Returns the number of connections that the relay has accepted. */
    public synchronized int getConnections() {
        return connections;
    }

    /** Closes the open connections; the relay goes on with new ones. */
    public void drop() {
        Socket[] open;
        synchronized (this) {
            open = sockets.toArray(new Socket[0]);
            sockets.clear();
        }
        for (Socket socket : open) {
            close(socket);
        }
    }

    @Override
    public void close() throws IOException {
        synchronized (this) {
            closed = true;
        }
        listener.close();
        drop();
    }

    private void accept() {
        while (true) {
            Socket client;
            try {
                client = listener.accept();
            } catch (IOException e) {
                // the relay was closed
                return;
            }
            synchronized (this) {
                ++connections;
            }
            Socket target = null;
            try {
                target = new Socket(InetAddress.getByName("127.0.0.1"), targetPort);
            } catch (IOException e) {
                close(client);
                continue;
            }
            synchronized (this) {
                if (closed) {
                    close(client);
                    close(target);
                    return;
                }
                sockets.add(client);
                sockets.add(target);
            }
            Socket to = target;
            start(() -> copy(client, to));
            start(() -> copy(to, client));
        }
    }

    // copies the data of one direction; the end of one direction ends the connection
    private void copy(Socket from, Socket to) {
        try {
            from.getInputStream().transferTo(to.getOutputStream());
        } catch (IOException e) {
            // a side closed the connection
        } finally {
            close(from);
            close(to);
            synchronized (this) {
                sockets.remove(from);
                sockets.remove(to);
            }
        }
    }

    private static void close(Socket socket) {
        try {
            socket.close();
        } catch (IOException e) {
            // nothing is left to close
        }
    }

    private static void start(Runnable code) {
        Thread thread = new Thread(code, "opcua-test-relay");
        thread.setDaemon(true);
        thread.start();
    }
}

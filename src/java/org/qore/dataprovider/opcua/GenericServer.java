/*  GenericServer.java Copyright 2026 Qore Technologies, s.r.o.

    Generic, Qorus-agnostic OPC UA server runtime (Epic B1).

    Builds a Milo 1.1.8 server address space from the schema snapshot contract used by the
    OPC UA client provider. Runtime behavior is driven by an optional Qore callback dispatcher;
    the Java side remains generic and contains no Qorus references.

    Permission is hereby granted, free of charge, to any person obtaining a copy of this software and
    associated documentation files (the "Software"), to deal in the Software without restriction.
    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND.
*/

package org.qore.dataprovider.opcua;

import java.net.InetSocketAddress;
import java.nio.channels.ServerSocketChannel;
import java.time.Instant;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Collections;
import java.util.Deque;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.concurrent.ConcurrentHashMap;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicReference;

import io.netty.bootstrap.ServerBootstrap;
import io.netty.channel.ChannelHandlerContext;
import io.netty.channel.ChannelInitializer;
import io.netty.channel.ChannelOutboundHandlerAdapter;
import io.netty.channel.ChannelPromise;
import io.netty.channel.EventLoopGroup;
import io.netty.channel.group.ChannelGroup;
import io.netty.channel.group.ChannelMatcher;
import io.netty.channel.group.ChannelMatchers;
import io.netty.channel.group.DefaultChannelGroup;
import io.netty.channel.nio.NioEventLoopGroup;
import io.netty.channel.socket.SocketChannel;
import io.netty.channel.socket.nio.NioServerSocketChannel;
import io.netty.util.concurrent.DefaultThreadFactory;
import io.netty.util.concurrent.GlobalEventExecutor;
import io.netty.util.concurrent.ImmediateEventExecutor;

import org.qore.jni.Hash;
import org.qore.opcua.addressspace.AddressSpaceSchema;
import org.qore.jni.QoreClosure;

import org.eclipse.milo.opcua.sdk.core.Reference;
import org.eclipse.milo.opcua.sdk.server.AddressSpace.BrowseContext;
import org.eclipse.milo.opcua.sdk.server.AddressSpace.CallContext;
import org.eclipse.milo.opcua.sdk.server.AddressSpace.HistoryReadContext;
import org.eclipse.milo.opcua.sdk.server.AddressSpace.ReadContext;
import org.eclipse.milo.opcua.sdk.server.AddressSpace.ReferenceResult;
import org.eclipse.milo.opcua.sdk.server.AddressSpace.WriteContext;
import org.eclipse.milo.opcua.sdk.server.EndpointConfig;
import org.eclipse.milo.opcua.sdk.server.Lifecycle;
import org.eclipse.milo.opcua.sdk.server.ManagedNamespaceWithLifecycle;
import org.eclipse.milo.opcua.sdk.server.OpcUaServer;
import org.eclipse.milo.opcua.sdk.server.OpcUaServerConfig;
import org.eclipse.milo.opcua.sdk.server.identity.AnonymousIdentityValidator;
import org.eclipse.milo.opcua.sdk.server.items.DataItem;
import org.eclipse.milo.opcua.sdk.server.items.MonitoredItem;
import org.eclipse.milo.opcua.sdk.server.methods.AbstractMethodInvocationHandler;
import org.eclipse.milo.opcua.sdk.server.nodes.UaFolderNode;
import org.eclipse.milo.opcua.sdk.server.nodes.UaMethodNode;
import org.eclipse.milo.opcua.sdk.server.nodes.UaVariableNode;
import org.eclipse.milo.opcua.sdk.server.util.SubscriptionModel;
import org.eclipse.milo.opcua.stack.core.AttributeId;
import org.eclipse.milo.opcua.stack.core.NodeIds;
import org.eclipse.milo.opcua.stack.core.StatusCodes;
import org.eclipse.milo.opcua.stack.core.UaException;
import org.eclipse.milo.opcua.stack.core.encoding.EncodingContext;
import org.eclipse.milo.opcua.stack.core.security.DefaultCertificateManager;
import org.eclipse.milo.opcua.stack.core.security.MemoryCertificateQuarantine;
import org.eclipse.milo.opcua.stack.core.security.SecurityPolicy;
import org.eclipse.milo.opcua.stack.core.types.builtin.ByteString;
import org.eclipse.milo.opcua.stack.core.types.builtin.DataValue;
import org.eclipse.milo.opcua.stack.core.types.builtin.DateTime;
import org.eclipse.milo.opcua.stack.core.types.builtin.ExtensionObject;
import org.eclipse.milo.opcua.stack.core.types.builtin.LocalizedText;
import org.eclipse.milo.opcua.stack.core.types.builtin.NodeId;
import org.eclipse.milo.opcua.stack.core.types.builtin.QualifiedName;
import org.eclipse.milo.opcua.stack.core.types.builtin.StatusCode;
import org.eclipse.milo.opcua.stack.core.types.builtin.Variant;
import org.eclipse.milo.opcua.stack.core.types.builtin.unsigned.UByte;
import org.eclipse.milo.opcua.stack.core.types.builtin.unsigned.UInteger;
import org.eclipse.milo.opcua.stack.core.types.enumerated.MessageSecurityMode;
import org.eclipse.milo.opcua.stack.core.types.enumerated.TimestampsToReturn;
import org.eclipse.milo.opcua.stack.core.types.structured.Argument;
import org.eclipse.milo.opcua.stack.core.types.structured.BrowseDescription;
import org.eclipse.milo.opcua.stack.core.types.structured.CallMethodRequest;
import org.eclipse.milo.opcua.stack.core.types.structured.CallMethodResult;
import org.eclipse.milo.opcua.stack.core.types.structured.HistoryData;
import org.eclipse.milo.opcua.stack.core.types.structured.HistoryReadDetails;
import org.eclipse.milo.opcua.stack.core.types.structured.HistoryReadResult;
import org.eclipse.milo.opcua.stack.core.types.structured.HistoryReadValueId;
import org.eclipse.milo.opcua.stack.core.types.structured.ReadValueId;
import org.eclipse.milo.opcua.stack.core.types.structured.ViewDescription;
import org.eclipse.milo.opcua.stack.core.types.structured.WriteValue;
import org.eclipse.milo.opcua.stack.core.transport.TransportProfile;
import org.eclipse.milo.opcua.stack.transport.server.OpcServerTransport;
import org.eclipse.milo.opcua.stack.transport.server.ServerApplicationContext;
import org.eclipse.milo.opcua.stack.transport.server.tcp.OpcTcpServerTransportConfig;
import org.eclipse.milo.opcua.stack.transport.server.uasc.UascServerHelloHandler;

/** Generic Milo OPC UA server materialized from a Qore OPC UA schema snapshot. */
public class GenericServer {
    /** Default custom namespace URI used when the schema does not carry one. */
    public static final String DEFAULT_NAMESPACE_URI = "urn:qore:opcua:server";

    /** Default per-node cap for implicit in-memory history values. */
    public static final int DEFAULT_MAX_HISTORY_VALUES = 1024;

    private static final String UA_NAMESPACE = "http://opcfoundation.org/UA/";

    private final Map<String, Object> options;
    private final QoreClosure callback;
    private final String bindAddress;
    private final String hostname;
    // the port; an OS-assigned port is assigned again when a stopped server is started again
    private volatile int port;
    // whether the port is assigned by the OS (a port option of 0)
    private final boolean osAssignedPort;
    // the listener holding the port: an OS-assigned port from the server's creation, a configured port from its start,
    // until the port is released; null otherwise
    private volatile ServerSocketChannel listener;
    // the event loop serving the listener and its connections, from the server's start until the port is released,
    // or null
    private volatile EventLoopGroup listenerEventLoop;
    private final String path;
    private final String namespaceUri;
    private final int maxHistoryValues;
    // the Milo server and its namespace; a Milo server cannot be started again once it has been shut down, so both
    // are made again when a stopped server is started again (qore#6915)
    private volatile OpcUaServer server;
    private volatile RuntimeNamespace namespace;
    private final Hash schemaSnapshot = new Hash();
    private volatile boolean started;
    // true once the Milo server has been shut down, until it has been made again
    private boolean shutDown;

    // test hook (see holdPortReleaseForTest()): the hold armed for the next listener channel closed, the hold last
    // armed, whether the hold ends once stop() waits for the release, and whether the close of a listener channel took
    // the armed hold
    private static final AtomicReference<CountDownLatch> portReleaseHoldArmed = new AtomicReference<>();
    private static volatile CountDownLatch portReleaseHold;
    private static volatile boolean portReleaseHoldUntilWaited;
    private static volatile boolean portReleaseHeld;
    // the thread running the close handler of a listener whose close took the hold, while it runs it, and whether the
    // hold began there, in the task of the listener's close (see isPortReleaseHeldInCloseTaskForTest())
    private static volatile Thread portReleaseHoldCloseThread;
    private static volatile boolean portReleaseHeldInCloseTask;
    // whether a test hold ended because its bound expired, not because it was released
    private static volatile boolean portReleaseHoldTimedOut;
    // the bound of a test hold, which a test that fails before releasing it does not hold forever
    private static final long PORT_RELEASE_HOLD_TIMEOUT_SECONDS = 60;
    // the default bound of the wait for the release of an OS-assigned port when the server is stopped
    private static final long DEFAULT_PORT_RELEASE_TIMEOUT_MILLIS = 30000;
    // the bound of the wait for the release of an OS-assigned port (see setPortReleaseTimeoutForTest())
    private static volatile long portReleaseTimeoutMillis = DEFAULT_PORT_RELEASE_TIMEOUT_MILLIS;
    // test hook (see completeListenerCloseFirstForTest()): whether the next listener channel bound returns from a
    // close() made outside its event loop only once the close has completed
    private static volatile boolean listenerCloseCompletesFirst;
    // test hook (see stallCloseListenersForTest()): the stall armed for the next listener channel closed, and the
    // stall that stop() ends when it waits for the release
    private static final AtomicReference<CountDownLatch> closeListenersStallArmed = new AtomicReference<>();
    private static volatile CountDownLatch closeListenersStall;

    /** Creates a server without a runtime callback dispatcher. */
    public GenericServer(Map<String, Object> options) throws Exception {
        this(options, null);
    }

    /** Creates a server with an optional Qore callback dispatcher. */
    public GenericServer(Map<String, Object> options, QoreClosure callback) throws Exception {
        this.options = normalizeOptions(options);
        this.callback = callback;
        this.bindAddress = bindAddressOption(this.options);
        this.hostname = stringOption("hostname", bindAddress);
        int requestedPort = portOption(this.options);
        if (requestedPort < 0 || requestedPort > 65535) {
            throw new IllegalArgumentException("port must be between 0 and 65535");
        }
        this.path = normalizePath(stringOption("path", "/qore"));
        this.namespaceUri = resolveNamespaceUri(this.options);
        this.maxHistoryValues = intOption("max_history_values", DEFAULT_MAX_HISTORY_VALUES);
        if (maxHistoryValues < 0) {
            throw new IllegalArgumentException("max_history_values must be greater than or equal to 0");
        }
        validateLoopbackOnlyEndpoint();

        // A port of 0 lets the OS assign a free port.  The port is reserved now, as the endpoint configuration, which
        // discovery returns to clients, needs it, and is held until the server is stopped: a port chosen in advance can
        // be taken by another socket before the server binds it.
        osAssignedPort = requestedPort == 0;
        if (osAssignedPort) {
            listener = reservePort(bindAddress, 0);
            this.port = ((InetSocketAddress) listener.getLocalAddress()).getPort();
        } else {
            this.port = requestedPort;
        }
        try {
            this.server = createServer();
            this.namespace = new RuntimeNamespace(server);
            this.namespace.startup();
        } catch (Exception | Error e) {
            releasePort(e);
            throw e;
        }
    }

    /** Returns the bind address and port, as {@code bind_address} and {@code port}, that the given options
        configure; a port of 0 means a port that the OS assigns when the server is created.
    */
    public static Hash getBindTarget(Map<String, Object> options) {
        Map<String, Object> opts = options != null ? options : Collections.emptyMap();
        Hash rv = new Hash();
        rv.put("bind_address", bindAddressOption(opts));
        rv.put("port", (long) portOption(opts));
        return rv;
    }

    private static String bindAddressOption(Map<String, Object> options) {
        Object value = options.get("bind_address");
        return value != null ? String.valueOf(value) : "127.0.0.1";
    }

    private static int portOption(Map<String, Object> options) {
        Object value = options.get("port");
        return value instanceof Number ? ((Number) value).intValue() : 48400;
    }

    private static ServerSocketChannel reservePort(String address, int port) throws Exception {
        ServerSocketChannel rv = ServerSocketChannel.open();
        try {
            rv.bind(new InetSocketAddress(address, port));
        } catch (Exception | Error e) {
            try {
                rv.close();
            } catch (Exception closeError) {
                e.addSuppressed(closeError);
            }
            throw e;
        }
        return rv;
    }

    private void releasePort() throws Exception {
        Exception failure = null;
        ServerSocketChannel l = listener;
        if (l != null) {
            listener = null;
            try {
                l.close();
            } catch (Exception e) {
                failure = e;
            }
        }
        // the event loop is terminated even if the listener could not be closed, which a failure to terminate it
        // does not replace
        try {
            awaitListenerEventLoopTermination();
        } catch (Exception e) {
            if (failure == null) {
                failure = e;
            } else {
                failure.addSuppressed(e);
            }
        }
        if (failure != null) {
            throw failure;
        }
    }

    // A closed channel that is registered with a selector keeps its socket, and so the port, until the selector
    // deregisters it, which the event loop does in its next select, after the channel's close has completed: the
    // port is released for certain only once the event loop, which closes its selector when it terminates, has
    // terminated.  If it does not terminate in time, it is kept, so stop() can be called again to wait for it.
    private void awaitListenerEventLoopTermination() throws Exception {
        EventLoopGroup group = listenerEventLoop;
        if (group == null) {
            return;
        }
        group.shutdownGracefully(0, 0, TimeUnit.SECONDS);
        if (portReleaseHoldUntilWaited) {
            // a test hold of the release that ends once the release is waited for
            releasePortReleaseHoldForTest();
        }
        endCloseListenersStall();
        long timeout = portReleaseTimeoutMillis;
        if (!group.terminationFuture().await(timeout, TimeUnit.MILLISECONDS)) {
            throw new IllegalStateException((osAssignedPort ? "the OS-assigned port " : "the configured port ") + port
                + " was not released within " + timeout
                + " ms after the server was stopped; stop() can be called again to wait for the release");
        }
        listenerEventLoop = null;
    }

    // releases the port while the given failure is raised, which a failure to release it does not replace
    private void releasePort(Throwable failure) {
        try {
            releasePort();
        } catch (Exception releaseError) {
            failure.addSuppressed(releaseError);
        }
    }

    /** Test hook: holds the release of the next port, OS-assigned or configured, whose listener channel is closed

        The event loop that serves the listener is held in the task that closes the listener's channel, right after
        the close, so it cannot run a select, which would release the port, until releasePortReleaseHoldForTest() is
        called (or for at most 60 seconds), or, if \a untilWaited is true, until stop() waits for the release as well;
        this lets a test check deterministically that stop() returns only once the port is released.  The hold is
        taken by a close made through the channel's pipeline, as stop() makes it; a close that bypasses the pipeline
        (ex: when the event loop shuts down) does not take it, and it stays armed until it is released.  Not for
        production use.
    */
    public static void holdPortReleaseForTest(boolean untilWaited) {
        CountDownLatch hold = new CountDownLatch(1);
        portReleaseHeld = false;
        portReleaseHeldInCloseTask = false;
        portReleaseHoldTimedOut = false;
        portReleaseHoldUntilWaited = untilWaited;
        portReleaseHold = hold;
        portReleaseHoldArmed.set(hold);
    }

    /** Test hook: returns true if the close of a listener channel took the hold of holdPortReleaseForTest() */
    public static boolean isPortReleaseHeldForTest() {
        return portReleaseHeld;
    }

    /** Test hook: returns true if the hold of holdPortReleaseForTest() began in the task of the listener's close

        The close handler marks its thread around the close and the hold, so a hold that is a task of its own, which
        runs after the handler has returned, is not reported wherever it was queued.  Such a hold could follow a
        select, which the event loop can run between any two tasks, and which releases the port of the closed channel.
    */
    public static boolean isPortReleaseHeldInCloseTaskForTest() {
        return portReleaseHeldInCloseTask;
    }

    /** Test hook: returns true if a hold made by holdPortReleaseForTest() ended because its bound expired */
    public static boolean isPortReleaseHoldTimedOutForTest() {
        return portReleaseHoldTimedOut;
    }

    /** Test hook: releases a hold made by holdPortReleaseForTest(), if any */
    public static void releasePortReleaseHoldForTest() {
        portReleaseHoldArmed.set(null);
        portReleaseHoldUntilWaited = false;
        CountDownLatch hold = portReleaseHold;
        if (hold != null) {
            hold.countDown();
        }
        // a stall of the close future's listeners does not outlive the hold
        endCloseListenersStall();
    }

    /** Test hook: makes a close() of the next listener channel bound, made outside its event loop, return only once
        the close has completed

        This gives deterministically the order in which a close made by the event loop completes before the caller of
        close() can wait for it, so a test can check that stop() does not depend on the event loop to learn that the
        listener closed (the event loop may be held by holdPortReleaseForTest()).  Not for production use.
    */
    public static void completeListenerCloseFirstForTest(boolean enable) {
        listenerCloseCompletesFirst = enable;
    }

    /** Test hook: delays the close future's listeners of the next listener channel closed

        The listeners run once stop() waits for the release of the port or releasePortReleaseHoldForTest() is called,
        or after at most 60 seconds, which isPortReleaseHoldTimedOutForTest() then reports.  A close future wakes its
        waiters before it runs its listeners, so this gives deterministically the order in which stop() goes on from
        the listener's close before the event loop has run them.  Do not combine this with
        completeListenerCloseFirstForTest(), whose close waits for a promise that completes only after the stall, so
        stop() would block until the stall's bound.  Not for production use.
    */
    public static void stallCloseListenersForTest() {
        CountDownLatch stall = new CountDownLatch(1);
        closeListenersStall = stall;
        closeListenersStallArmed.set(stall);
    }

    // stalls the close future's listeners that follow this one if a test armed a stall
    private static void stallCloseListeners() {
        CountDownLatch stall = closeListenersStallArmed.getAndSet(null);
        if (stall == null) {
            return;
        }
        try {
            if (!stall.await(PORT_RELEASE_HOLD_TIMEOUT_SECONDS, TimeUnit.SECONDS)) {
                portReleaseHoldTimedOut = true;
            }
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
        }
    }

    // ends a stall made by stallCloseListenersForTest(), if any
    private static void endCloseListenersStall() {
        closeListenersStallArmed.set(null);
        CountDownLatch stall = closeListenersStall;
        if (stall != null) {
            closeListenersStall = null;
            stall.countDown();
        }
    }

    /** Test hook: sets the bound of the wait for the release of an OS-assigned port when the server is stopped

        @param millis the bound in milliseconds; 0 restores the default of 30 seconds

        Not for production use.
    */
    public static void setPortReleaseTimeoutForTest(long millis) {
        if (millis < 0) {
            throw new IllegalArgumentException("the port release timeout must not be negative");
        }
        portReleaseTimeoutMillis = millis == 0 ? DEFAULT_PORT_RELEASE_TIMEOUT_MILLIS : millis;
    }

    // takes the hold that a test armed, if any, for a listener channel that is about to be closed
    private static CountDownLatch takePortReleaseHold() {
        CountDownLatch hold = portReleaseHoldArmed.getAndSet(null);
        if (hold != null) {
            portReleaseHeld = true;
        }
        return hold;
    }

    // blocks the event loop until the given hold is released or its bound expires
    private static void awaitPortReleaseHold(CountDownLatch hold) {
        portReleaseHeldInCloseTask = portReleaseHoldCloseThread == Thread.currentThread();
        try {
            if (!hold.await(PORT_RELEASE_HOLD_TIMEOUT_SECONDS, TimeUnit.SECONDS)) {
                portReleaseHoldTimedOut = true;
            }
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
        }
    }

    private OpcUaServer createServer() {
        MemoryCertificateQuarantine quarantine = new MemoryCertificateQuarantine();
        DefaultCertificateManager certificateManager = new DefaultCertificateManager(quarantine);

        EndpointConfig endpoint = EndpointConfig.newBuilder()
            .setBindAddress(bindAddress)
            .setBindPort(port)
            .setHostname(hostname)
            .setPath(path)
            .setSecurityPolicy(SecurityPolicy.None)
            .setSecurityMode(MessageSecurityMode.None)
            .addTokenPolicy(OpcUaServerConfig.USER_TOKEN_POLICY_ANONYMOUS)
            .build();

        OpcUaServerConfig config = OpcUaServerConfig.builder()
            .setApplicationName(LocalizedText.english(stringOption("application_name", "Qore OPC UA Server")))
            .setApplicationUri(stringOption("application_uri", "urn:qore:opcua:server"))
            .setProductUri(stringOption("product_uri", "urn:qore:opcua:server"))
            .setEndpoints(Set.of(endpoint))
            .setCertificateManager(certificateManager)
            .setIdentityValidator(AnonymousIdentityValidator.INSTANCE)
            .build();

        // Milo's TCP transport cannot adopt a bound socket, and it serves its listener on Milo's shared event loop,
        // which is never terminated, so its stop cannot wait for the release of the port (qore#6870): the listener is
        // registered with Netty here, with Milo's protocol handler, on an event loop of its own.  An OS-assigned port
        // is reserved when the server is created, so it is never released between its reservation and the server's
        // start; a configured port is bound when the server starts.
        return new OpcUaServer(config, transportProfile -> new OpcServerTransport() {
            private final ChannelGroup channels = new DefaultChannelGroup(GlobalEventExecutor.INSTANCE);

            @Override
            public void bind(ServerApplicationContext context, InetSocketAddress address) throws Exception {
                ServerSocketChannel l = listener;
                if (l == null) {
                    if (osAssignedPort) {
                        throw new IllegalStateException("the reserved port " + port + " was released");
                    }
                    l = reservePort(bindAddress, port);
                    listener = l;
                }
                final ServerSocketChannel bound = l;
                OpcTcpServerTransportConfig transportConfig = OpcTcpServerTransportConfig.newBuilder().build();
                // a dedicated event loop, not Milo's shared one, which is never terminated: stop() waits for its
                // termination, as only that releases the port for certain (see awaitListenerEventLoopTermination())
                EventLoopGroup group = listenerEventLoop;
                if (group == null) {
                    group = new NioEventLoopGroup(1, new DefaultThreadFactory("qore-opcua-server-" + port, true));
                    listenerEventLoop = group;
                }
                io.netty.channel.Channel listenerChannel = new ServerBootstrap()
                    .channelFactory(() -> new NioServerSocketChannel(bound))
                    .group(group)
                    .childHandler(new ChannelInitializer<SocketChannel>() {
                        @Override
                        protected void initChannel(SocketChannel channel) {
                            channels.add(channel);
                            channel.pipeline().addLast(new UascServerHelloHandler(
                                transportConfig, context, TransportProfile.TCP_UASC_UABINARY));
                        }
                    })
                    .register().sync().channel();
                if (listenerCloseCompletesFirst) {
                    listenerCloseCompletesFirst = false;
                    // run by the thread that closes the channel, which it holds until the close has completed
                    listenerChannel.pipeline().addFirst(ImmediateEventExecutor.INSTANCE, "qore-close-completes-first",
                        new ChannelOutboundHandlerAdapter() {
                            @Override
                            public void close(ChannelHandlerContext ctx, ChannelPromise promise) throws Exception {
                                super.close(ctx, promise);
                                if (!ctx.channel().eventLoop().inEventLoop()) {
                                    promise.awaitUninterruptibly();
                                }
                            }
                        });
                }
                // the first listener of the close future, so it delays any other listener
                listenerChannel.closeFuture().addListener(f -> stallCloseListeners());
                // the hold is taken before the close, not by a listener of the close future: that future wakes its
                // waiters before it runs its listeners, so stop() could otherwise reach its wait for the release, which
                // ends the hold, before the hold was taken.  It blocks this task after the close, as the event loop
                // can run a select between two tasks, which would deregister the closed channel and release the port;
                // stop() needs nothing from the event loop to end it, as the close has completed the close future and
                // the close's promise by then.  This handler is added last, so it is next to the pipeline's head and
                // runs on the event loop, also when the handler above runs on the closing thread
                listenerChannel.pipeline().addFirst("qore-port-release-hold", new ChannelOutboundHandlerAdapter() {
                    @Override
                    public void close(ChannelHandlerContext ctx, ChannelPromise promise) throws Exception {
                        CountDownLatch hold = null;
                        try {
                            if (ctx.channel().isOpen()) {
                                hold = takePortReleaseHold();
                            }
                        } finally {
                            // always closed, as stop() waits for the close without a bound
                            if (hold != null) {
                                portReleaseHoldCloseThread = Thread.currentThread();
                            }
                            try {
                                super.close(ctx, promise);
                            } finally {
                                if (hold != null) {
                                    try {
                                        awaitPortReleaseHold(hold);
                                    } finally {
                                        portReleaseHoldCloseThread = null;
                                    }
                                }
                            }
                        }
                    }
                });
                channels.add(listenerChannel);
            }

            @Override
            public void unbind() {
                // the connections are closed before the listener, which shares their event loop, so a test hold of
                // the port release, which blocks the event loop in the listener's close, does not delay their close;
                // a connection accepted meanwhile is closed when the event loop terminates
                closeAndWait(channels, ChannelMatchers.isNonServerChannel());
                closeAndWait(channels, ChannelMatchers.isServerChannel());
            }
        });
    }

    /** Closes the matching channels of the given group and waits until they are closed

        Each channel's closeFuture() is waited for, not the group's ChannelGroupFuture: that future learns of a close
        from a listener added to the close's promise after close() returns, and if the event loop has completed the
        close by then, the listener runs as a task of the event loop, which can be busy for any time (qore#6891).  A
        close future wakes its waiters itself when the channel closes.
    */
    static void closeAndWait(ChannelGroup channels, ChannelMatcher matcher) {
        List<io.netty.channel.Channel> closing = new ArrayList<>();
        for (io.netty.channel.Channel channel : channels) {
            if (matcher.matches(channel)) {
                channel.close();
                closing.add(channel);
            }
        }
        for (io.netty.channel.Channel channel : closing) {
            channel.closeFuture().awaitUninterruptibly();
        }
    }

    /** Starts the server and blocks until the endpoint is listening

        A server that was stopped is started again with the same options; the values and history of its endpoints are
        kept.  An OS-assigned port is assigned again, so getPort() can return another port then.
    */
    public synchronized void start() throws Exception {
        if (!started) {
            if (shutDown) {
                recreateServer();
            }
            server.startup().get();
            started = true;
        }
    }

    // makes the Milo server and its namespace again for a start after a stop, with the values and history of the
    // endpoints of the previous namespace (qore#6915)
    private void recreateServer() throws Exception {
        if (osAssignedPort) {
            listener = reservePort(bindAddress, 0);
            port = ((InetSocketAddress) listener.getLocalAddress()).getPort();
        }
        RuntimeNamespace previous = namespace;
        try {
            OpcUaServer newServer = createServer();
            RuntimeNamespace newNamespace = new RuntimeNamespace(newServer);
            newNamespace.startup();
            newNamespace.takeValuesFrom(previous);
            server = newServer;
            namespace = newNamespace;
            shutDown = false;
        } catch (Exception | Error e) {
            releasePort(e);
            throw e;
        }
    }

    /** Stops the server and blocks until shutdown is complete and its port, OS-assigned or configured, is released

        @throws IllegalStateException if the port is not released within 30 seconds; stop() can then be called again
        to wait for the release
    */
    public synchronized void stop() throws Exception {
        try {
            if (started) {
                server.shutdown().get();
                started = false;
                shutDown = true;
            }
        } catch (Exception | Error e) {
            releasePort(e);
            throw e;
        }
        // the server's channel closed the listener, which a server that was never started still holds; the port is
        // released once the listener's event loop has terminated
        releasePort();
    }

    /** Returns the configured endpoint URL. */
    public String getEndpointUrl() {
        return "opc.tcp://" + formatHostForUrl(hostname) + ":" + port + path;
    }

    /** Wraps unbracketed IPv6 literals in {@code [...]} so the host is valid in a URL. */
    private static String formatHostForUrl(String host) {
        if (host.indexOf(':') >= 0 && host.indexOf('[') < 0) {
            return "[" + host + "]";
        }
        return host;
    }

    /** Returns the local address used for the server socket bind. */
    public String getBindAddress() {
        return bindAddress;
    }

    /** Returns the TCP port used for the server socket bind. */
    public int getPort() {
        return port;
    }

    /** Returns the number of the client sessions that the server holds.

        <p>A client that disconnects closes its session; a session that a client leaves open is held until it times
        out (qore#9331).</p>

        @return the number of the server's current sessions
    */
    public int getSessionCount() {
        return server.getSessionManager().getCurrentSessionCount().intValue();
    }

    /** Returns the materialized schema snapshot with actual server NodeIds. */
    public Hash getSchemaSnapshot() {
        synchronized (schemaSnapshot) {
            return deepCopyHash(schemaSnapshot);
        }
    }

    /** Returns one endpoint by stable endpoint id, or null if it does not exist. */
    public Hash getEndpoint(String endpointId) {
        Endpoint endpoint = namespace.byEndpointId.get(endpointId);
        return endpoint != null ? deepCopyHash(endpoint.snapshot) : null;
    }

    /** Sets a variable endpoint value and notifies monitored items. */
    public void setValue(String endpointId, Object value) throws Exception {
        namespace.setEndpointValue(endpointId, value, true);
    }

    /** Alias for setValue() used by embedders to publish a data change explicitly. */
    public void publishDataChange(String endpointId, Object value) throws Exception {
        setValue(endpointId, value);
    }

    /** Dispatches an application event to the runtime callback. */
    public Hash publishEvent(Map<String, Object> event) throws Throwable {
        Hash info = new Hash();
        info.put("event", event != null ? new Hash(event) : new Hash());
        Hash rv = invokeCallback("event", info);
        return rv != null ? rv : new Hash();
    }

    /** Exports the materialized variable/method endpoints to a small NodeSet2 subset. */
    public String exportNodeSet2() {
        return AddressSpaceSchema.exportNodeSet2(getSchemaSnapshot());
    }

    private static Map<String, Object> normalizeOptions(Map<String, Object> options) {
        if (options == null) {
            return Collections.emptyMap();
        }
        Map<String, Object> normalized = new LinkedHashMap<>(options);
        for (String key : new String[] {"schema", "schema_snapshot"}) {
            Object value = normalized.get(key);
            if (value == null) {
                continue;
            }
            Map<String, Object> schema = asMap(value);
            if (schema == null) {
                throw new IllegalArgumentException(key + " must be a hash");
            }
            normalized.put(key, AddressSpaceSchema.describe(schema));
        }
        return normalized;
    }

    private void validateLoopbackOnlyEndpoint() {
        if (!isLoopbackAddress(bindAddress) || !isLoopbackAddress(hostname)) {
            throw new IllegalArgumentException("GenericServer uses anonymous SecurityPolicy.None endpoints and "
                + "therefore accepts only loopback bind_address and hostname values; got bind_address="
                + bindAddress + ", hostname=" + hostname);
        }
    }

    private static boolean isLoopbackAddress(String address) {
        if (address == null) {
            return false;
        }
        String normalized = address.trim().toLowerCase();
        if (normalized.startsWith("[") && normalized.endsWith("]")) {
            normalized = normalized.substring(1, normalized.length() - 1);
        }
        return "localhost".equals(normalized)
            || "::1".equals(normalized)
            || "0:0:0:0:0:0:0:1".equals(normalized)
            || isIpv4LoopbackAddress(normalized);
    }

    private static boolean isIpv4LoopbackAddress(String address) {
        String[] parts = address.split("\\.", -1);
        if (parts.length != 4 || !"127".equals(parts[0])) {
            return false;
        }
        for (int i = 1; i < parts.length; ++i) {
            String part = parts[i];
            if (part.isEmpty() || part.length() > 3) {
                return false;
            }
            for (int j = 0; j < part.length(); ++j) {
                if (!Character.isDigit(part.charAt(j))) {
                    return false;
                }
            }
            int value = Integer.parseInt(part);
            if (value < 0 || value > 255) {
                return false;
            }
        }
        return true;
    }

    private String stringOption(String key, String defaultValue) {
        Object value = options.get(key);
        return value != null ? String.valueOf(value) : defaultValue;
    }

    private int intOption(String key, int defaultValue) {
        Object value = options.get(key);
        return value instanceof Number ? ((Number) value).intValue() : defaultValue;
    }

    private static String normalizePath(String path) {
        if (path == null || path.isEmpty()) {
            return "/";
        }
        return path.startsWith("/") ? path : "/" + path;
    }

    private static String resolveNamespaceUri(Map<String, Object> options) {
        Object value = options.get("namespace_uri");
        if (value != null) {
            return String.valueOf(value);
        }
        Map<String, Object> snapshot = mapOption(options, "schema", "schema_snapshot");
        if (snapshot != null) {
            Map<String, Object> namespaces = asMap(snapshot.get("namespaces"));
            if (namespaces != null) {
                for (Object uri : namespaces.values()) {
                    if (uri != null && !UA_NAMESPACE.equals(String.valueOf(uri))) {
                        return String.valueOf(uri);
                    }
                }
            }
        }
        return DEFAULT_NAMESPACE_URI;
    }

    private static Map<String, Object> mapOption(Map<String, Object> options, String... keys) {
        for (String key : keys) {
            Map<String, Object> map = asMap(options.get(key));
            if (map != null) {
                return map;
            }
        }
        return null;
    }

    @SuppressWarnings("unchecked")
    private static Map<String, Object> asMap(Object value) {
        return value instanceof Map ? (Map<String, Object>) value : null;
    }

    private static List<Object> asList(Object value) {
        if (value == null) {
            return Collections.emptyList();
        }
        if (value instanceof List) {
            return new ArrayList<>((List<?>) value);
        }
        if (value instanceof Object[]) {
            Object[] array = (Object[]) value;
            List<Object> rv = new ArrayList<>(array.length);
            Collections.addAll(rv, array);
            return rv;
        }
        return Collections.emptyList();
    }

    private Hash invokeCallback(String operation, Hash info) throws Throwable {
        if (callback == null) {
            return null;
        }
        Object rv = callback.call(operation, info);
        if (rv instanceof Hash) {
            return (Hash) rv;
        }
        if (rv instanceof Map) {
            return new Hash(asMap(rv));
        }
        return null;
    }

    private StatusCode authorize(String operation, Endpoint endpoint) {
        if (callback == null) {
            return StatusCode.GOOD;
        }
        try {
            Hash info = endpoint != null ? endpointInfo(endpoint) : new Hash();
            info.put("requested_operation", operation);
            Hash rv = invokeCallback("authorize", info);
            return statusFromCallback(rv, StatusCode.GOOD);
        } catch (Throwable t) {
            return new StatusCode(StatusCodes.Bad_UserAccessDenied);
        }
    }

    private static StatusCode statusFromCallback(Hash rv, StatusCode defaultStatus) {
        if (rv == null) {
            return defaultStatus;
        }
        if (rv.containsKey("allow") && Boolean.FALSE.equals(rv.get("allow"))) {
            return new StatusCode(StatusCodes.Bad_UserAccessDenied);
        }
        Object code = rv.get("status_code");
        if (code instanceof Number) {
            return new StatusCode(((Number) code).longValue());
        }
        return defaultStatus;
    }

    private static Hash endpointInfo(Endpoint endpoint) {
        Hash info = deepCopyHash(endpoint.snapshot);
        if (!endpoint.method && endpoint.node != null) {
            info.put("value", ValueCodec.readVariant(endpoint.node.getValue().getValue()));
        }
        return info;
    }

    private static Hash deepCopyHash(Map<String, Object> src) {
        Hash rv = new Hash();
        for (Map.Entry<String, Object> entry : src.entrySet()) {
            rv.put(entry.getKey(), deepCopyValue(entry.getValue()));
        }
        return rv;
    }

    private static Object deepCopyValue(Object value) {
        if (value instanceof Map) {
            return deepCopyHash(asMap(value));
        }
        if (value instanceof List) {
            List<Object> rv = new ArrayList<>();
            for (Object element : (List<?>) value) {
                rv.add(deepCopyValue(element));
            }
            return rv;
        }
        if (value instanceof Object[]) {
            List<Object> rv = new ArrayList<>();
            for (Object element : (Object[]) value) {
                rv.add(deepCopyValue(element));
            }
            return rv;
        }
        return value;
    }

    private final class RuntimeNamespace extends ManagedNamespaceWithLifecycle {
        private final SubscriptionModel subscriptionModel;
        private final List<Endpoint> orderedEndpoints = new ArrayList<>();
        private final Map<String, Endpoint> byEndpointId = new ConcurrentHashMap<>();
        private final Map<NodeId, Endpoint> byNodeId = new ConcurrentHashMap<>();
        private final Map<NodeId, Deque<DataValue>> history = new ConcurrentHashMap<>();

        RuntimeNamespace(OpcUaServer server) {
            super(server, namespaceUri);
            subscriptionModel = new SubscriptionModel(server, this);
            getLifecycleManager().addLifecycle(subscriptionModel);
            getLifecycleManager().addLifecycle(new Lifecycle() {
                @Override public void startup() { addNodes(); }
                @Override public void shutdown() {}
            });
        }

        @Override public List<ReferenceResult> browse(BrowseContext context, ViewDescription view,
                List<NodeId> nodeIds) {
            callbackOnly("browse", null, "node_ids", nodeIds);
            return super.browse(context, view, nodeIds);
        }

        @Override public List<DataValue> read(ReadContext context, Double maxAge,
                TimestampsToReturn timestamps, List<ReadValueId> readValueIds) {
            List<DataValue> rv = new ArrayList<>(readValueIds.size());
            List<ReadValueId> superReads = new ArrayList<>();
            List<Integer> superIndexes = new ArrayList<>();

            for (int i = 0; i < readValueIds.size(); ++i) {
                ReadValueId read = readValueIds.get(i);
                Endpoint endpoint = byNodeId.get(read.getNodeId());
                if (endpoint != null
                        && read.getAttributeId().intValue() == AttributeId.Value.uid().intValue()) {
                    StatusCode auth = authorize("read", endpoint);
                    if (auth.isBad()) {
                        rv.add(statusDataValue(auth));
                        continue;
                    }
                    try {
                        Hash info = endpointInfo(endpoint);
                        Hash cb = invokeCallback("read", info);
                        StatusCode status = statusFromCallback(cb, StatusCode.GOOD);
                        if (status.isBad()) {
                            rv.add(statusDataValue(status));
                            continue;
                        }
                        if (cb != null && cb.containsKey("value")) {
                            setEndpointValue(endpoint, cb.get("value"), false);
                        }
                        rv.add(ensureStatus(endpoint.node.getValue()));
                        continue;
                    } catch (Throwable t) {
                        rv.add(statusDataValue(new StatusCode(StatusCodes.Bad_InternalError)));
                        continue;
                    }
                }
                rv.add(null);
                superReads.add(read);
                superIndexes.add(i);
            }

            if (!superReads.isEmpty()) {
                List<DataValue> values = super.read(context, maxAge, timestamps, superReads);
                for (int i = 0; i < values.size(); ++i) {
                    rv.set(superIndexes.get(i), values.get(i));
                }
            }
            return rv;
        }

        @Override public List<StatusCode> write(WriteContext context, List<WriteValue> writeValues) {
            List<WriteValue> effectiveWrites = new ArrayList<>(writeValues.size());
            List<Integer> superIndexes = new ArrayList<>();
            List<StatusCode> rv = new ArrayList<>(Collections.nCopies(writeValues.size(), null));

            for (int i = 0; i < writeValues.size(); ++i) {
                WriteValue write = writeValues.get(i);
                Endpoint endpoint = byNodeId.get(write.getNodeId());
                if (endpoint != null
                        && write.getAttributeId().intValue() == AttributeId.Value.uid().intValue()) {
                    StatusCode auth = authorize("write", endpoint);
                    if (auth.isBad()) {
                        rv.set(i, auth);
                        continue;
                    }
                    if (!endpoint.writable) {
                        rv.set(i, new StatusCode(StatusCodes.Bad_NotWritable));
                        continue;
                    }
                    if (write.getIndexRange() != null && !write.getIndexRange().isEmpty()) {
                        rv.set(i, new StatusCode(StatusCodes.Bad_WriteNotSupported));
                        continue;
                    }
                    try {
                        Object requested = ValueCodec.readVariant(write.getValue().getValue());
                        Hash info = endpointInfo(endpoint);
                        info.put("value", requested);
                        Hash cb = invokeCallback("write", info);
                        StatusCode status = statusFromCallback(cb, StatusCode.GOOD);
                        if (status.isBad()) {
                            rv.set(i, status);
                            continue;
                        }
                        Object value = cb != null && cb.containsKey("value") ? cb.get("value") : requested;
                        DataValue dataValue = goodDataValue(variantFor(endpoint, value));
                        endpoint.node.setValue(dataValue);
                        addHistory(endpoint, dataValue);
                        rv.set(i, StatusCode.GOOD);
                        continue;
                    } catch (Throwable t) {
                        rv.set(i, new StatusCode(StatusCodes.Bad_InternalError));
                        continue;
                    }
                }
                effectiveWrites.add(write);
                superIndexes.add(i);
            }

            if (!effectiveWrites.isEmpty()) {
                List<StatusCode> statuses = super.write(context, effectiveWrites);
                for (int i = 0; i < statuses.size(); ++i) {
                    StatusCode status = statuses.get(i);
                    int originalIndex = superIndexes.get(i);
                    rv.set(originalIndex, status);
                    if (status.isGood()) {
                        Endpoint endpoint = byNodeId.get(effectiveWrites.get(i).getNodeId());
                        if (endpoint != null) {
                            addHistory(endpoint, endpoint.node.getValue());
                        }
                    }
                }
            }
            return rv;
        }

        @Override public List<CallMethodResult> call(CallContext context, List<CallMethodRequest> requests) {
            callbackOnly("call-service", null, "count", requests.size());
            return super.call(context, requests);
        }

        @Override public List<HistoryReadResult> historyRead(HistoryReadContext context,
                HistoryReadDetails details, TimestampsToReturn timestamps,
                List<HistoryReadValueId> nodesToRead) {
            EncodingContext encodingContext = getServer().getStaticEncodingContext();
            List<HistoryReadResult> rv = new ArrayList<>();
            for (HistoryReadValueId id : nodesToRead) {
                Endpoint endpoint = byNodeId.get(id.getNodeId());
                if (endpoint == null) {
                    rv.add(new HistoryReadResult(new StatusCode(StatusCodes.Bad_NodeIdUnknown),
                        ByteString.NULL_VALUE, null));
                    continue;
                }
                StatusCode auth = authorize("history-read", endpoint);
                if (auth.isBad()) {
                    rv.add(new HistoryReadResult(auth, ByteString.NULL_VALUE, null));
                    continue;
                }
                try {
                    List<DataValue> values = historySnapshot(id.getNodeId());
                    Hash cb = invokeCallback("history-read", endpointInfo(endpoint));
                    StatusCode status = statusFromCallback(cb, StatusCode.GOOD);
                    if (status.isBad()) {
                        rv.add(new HistoryReadResult(status, ByteString.NULL_VALUE, null));
                        continue;
                    }
                    if (cb != null && cb.containsKey("values")) {
                        values = new ArrayList<>();
                        for (Object value : asList(cb.get("values"))) {
                            values.add(new DataValue(variantFor(endpoint, value), StatusCode.GOOD,
                                new DateTime(Instant.now())));
                        }
                    }
                    ExtensionObject encoded = ExtensionObject.encode(encodingContext,
                        new HistoryData(values.toArray(new DataValue[0])));
                    rv.add(new HistoryReadResult(StatusCode.GOOD, ByteString.NULL_VALUE, encoded));
                } catch (Throwable t) {
                    rv.add(new HistoryReadResult(new StatusCode(StatusCodes.Bad_InternalError),
                        ByteString.NULL_VALUE, null));
                }
            }
            return rv;
        }

        @Override public void onDataItemsCreated(List<DataItem> dataItems) {
            subscriptionModel.onDataItemsCreated(dataItems);
            callbackOnly("subscription", null, "event", "created", "count", dataItems.size());
        }

        @Override public void onDataItemsModified(List<DataItem> dataItems) {
            subscriptionModel.onDataItemsModified(dataItems);
            callbackOnly("subscription", null, "event", "modified", "count", dataItems.size());
        }

        @Override public void onDataItemsDeleted(List<DataItem> dataItems) {
            subscriptionModel.onDataItemsDeleted(dataItems);
            callbackOnly("subscription", null, "event", "deleted", "count", dataItems.size());
        }

        @Override public void onMonitoringModeChanged(List<MonitoredItem> monitoredItems) {
            subscriptionModel.onMonitoringModeChanged(monitoredItems);
            callbackOnly("subscription", null, "event", "mode-changed", "count", monitoredItems.size());
        }

        // takes the values and the history of the endpoints of the given namespace, of the same schema, for the
        // endpoints with the same IDs (a server started again; qore#6915)
        void takeValuesFrom(RuntimeNamespace previous) {
            for (Endpoint old : previous.orderedEndpoints) {
                Endpoint endpoint = byEndpointId.get(old.endpointId);
                if (endpoint == null) {
                    continue;
                }
                if (endpoint.node != null && old.node != null) {
                    endpoint.node.setValue(old.node.getValue());
                }
                Deque<DataValue> values = previous.history.get(old.nodeId);
                if (values != null) {
                    synchronized (values) {
                        history.put(endpoint.nodeId, new ArrayDeque<>(values));
                    }
                }
            }
        }

        void setEndpointValue(String endpointId, Object value, boolean invokeEventCallback)
                throws Exception {
            Endpoint endpoint = byEndpointId.get(endpointId);
            if (endpoint == null) {
                throw new IllegalArgumentException("unknown OPC UA endpoint id: " + endpointId);
            }
            setEndpointValue(endpoint, value, invokeEventCallback);
        }

        private void setEndpointValue(Endpoint endpoint, Object value, boolean invokeEventCallback)
                throws Exception {
            if (endpoint.method || endpoint.node == null) {
                throw new IllegalArgumentException("OPC UA endpoint id " + endpoint.endpointId
                    + " is a method endpoint and has no variable value to set");
            }
            endpoint.node.setValue(new DataValue(variantFor(endpoint, value), StatusCode.GOOD,
                new DateTime(Instant.now())));
            addHistory(endpoint, endpoint.node.getValue());
            if (invokeEventCallback) {
                callbackOnly("data-change", endpoint, "value", value);
            }
        }

        private void addNodes() {
            int idx = getNamespaceIndex().intValue();
            Map<String, UaFolderNode> folders = new HashMap<>();
            List<Object> endpointSnapshots = new ArrayList<>();

            Map<String, Object> snapshot = mapOption(options, "schema", "schema_snapshot");
            RootConfig rootConfig = rootConfigFor(idx, snapshot);
            List<Object> endpointSpecs = snapshot != null ? asList(snapshot.get("endpoints"))
                : asList(options.get("endpoints"));
            if (endpointSpecs.isEmpty()) {
                throw new IllegalArgumentException("GenericServer requires schema.endpoints or endpoints");
            }

            // a browse path segment may name an endpoint rather than a folder (a variable with
            // properties, say), so every endpoint's materialized NodeId has to be known before any node
            // is built; otherwise the segment would be materialized a second time as a folder and the
            // address space would carry two sibling nodes with the same browse name
            List<Map<String, Object>> specs = new ArrayList<>();
            List<EndpointIdentity> identities = new ArrayList<>();
            Map<String, NodeId> endpointNodeIds = new HashMap<>();
            for (Object specObj : endpointSpecs) {
                Map<String, Object> spec = asMap(specObj);
                if (spec == null) {
                    continue;
                }
                try {
                    EndpointIdentity identity = identityFor(idx, spec);
                    specs.add(spec);
                    identities.add(identity);
                    endpointNodeIds.put(identity.localPath, identity.nodeId);
                } catch (Exception e) {
                    throw new IllegalArgumentException("error resolving OPC UA endpoint " + spec, e);
                }
            }

            for (int i = 0; i < specs.size(); ++i) {
                Map<String, Object> spec = specs.get(i);
                try {
                    Endpoint endpoint = buildEndpoint(idx, folders, rootConfig, endpointNodeIds,
                        identities.get(i), spec);
                    orderedEndpoints.add(endpoint);
                    byEndpointId.put(endpoint.endpointId, endpoint);
                    if (!endpoint.method) {
                        byNodeId.put(endpoint.nodeId, endpoint);
                        addHistory(endpoint, endpoint.node.getValue());
                    }
                    endpointSnapshots.add(endpoint.snapshot);
                } catch (Exception e) {
                    throw new IllegalArgumentException("error materializing OPC UA endpoint " + spec, e);
                }
            }

            Hash namespaces = new Hash();
            namespaces.put("0", UA_NAMESPACE);
            namespaces.put(String.valueOf(idx), namespaceUri);

            synchronized (schemaSnapshot) {
                schemaSnapshot.clear();
                schemaSnapshot.put("opcua", AddressSpaceSchema.OPCUA_VERSION);
                schemaSnapshot.put("contract_version", SchemaResolver.CONTRACT_VERSION);
                schemaSnapshot.put("source", "server");
                schemaSnapshot.put("namespaces", namespaces);
                if (rootConfig != null) {
                    schemaSnapshot.put("root_node_id", rootConfig.materializedNodeId.toParseableString());
                    schemaSnapshot.put("root_browse_path", rootConfig.materializedBrowsePath);
                }
                schemaSnapshot.put("endpoints", endpointSnapshots);
            }
        }

        /** Resolves the identity a spec's node gets when it is materialized, without building it. */
        private EndpointIdentity identityFor(int idx, Map<String, Object> spec) throws Exception {
            boolean method = stringValue(spec.get("kind"), "variable").startsWith("method");
            String localName = endpointLocalName(spec);
            String parentPath = parentPath(spec);
            String browsePath = actualBrowsePath(idx, parentPath, localName);
            String endpointId = stringValue(spec.get("endpoint_id"), null);
            if (endpointId == null || endpointId.isEmpty()) {
                endpointId = SchemaResolver.deriveEndpointId(namespaceUri, browsePath,
                    method ? "method-call" : "variable");
            }
            return new EndpointIdentity(method, localName, parentPath, browsePath, endpointId,
                nodeIdFor(idx, spec, localName, endpointId, method));
        }

        private Endpoint buildEndpoint(int idx, Map<String, UaFolderNode> folders,
                RootConfig rootConfig, Map<String, NodeId> endpointNodeIds, EndpointIdentity identity,
                Map<String, Object> spec) throws Exception {
            boolean method = identity.method;
            String localName = identity.localName;
            String parentPath = identity.parentPath;
            // the containing node is the endpoint at the containing path when there is one, so that a
            // node with children is not also materialized as a folder beside itself
            NodeId endpointParentNodeId = parentPath.isEmpty() ? null : endpointNodeIds.get(parentPath);
            UaFolderNode parent = parentPath.isEmpty() || endpointParentNodeId != null ? null
                : folderFor(idx, folders, rootConfig, endpointNodeIds, parentPath);
            String actualBrowsePath = identity.browsePath;
            String endpointId = identity.endpointId;
            NodeId nodeId = identity.nodeId;
            String displayName = stringValue(spec.get("display_name"), localName);

            Hash endpointSnapshot = new Hash();
            endpointSnapshot.put("endpoint_id", endpointId);
            endpointSnapshot.put("node_id", nodeId.toParseableString());
            endpointSnapshot.put("browse_name", idx + ":" + localName);
            endpointSnapshot.put("browse_path", actualBrowsePath);
            endpointSnapshot.put("namespace_uri", namespaceUri);
            endpointSnapshot.put("kind", method ? "method-call" : "variable");
            endpointSnapshot.put("node_class", method ? "Method" : "Variable");
            endpointSnapshot.put("display_name", displayName);

            if (method) {
                UaMethodNode node = UaMethodNode.builder(getNodeContext())
                    .setNodeId(nodeId)
                    .setBrowseName(new QualifiedName(idx, localName))
                    .setDisplayName(LocalizedText.english(displayName))
                    .build();
                Endpoint endpoint = new Endpoint(endpointId, nodeId, localName, displayName, true,
                    false, null, -1, null, false, null, endpointSnapshot);
                MethodHandler handler = new MethodHandler(node, endpoint, spec);
                node.setInputArguments(handler.getInputArguments());
                node.setOutputArguments(handler.getOutputArguments());
                node.setInvocationHandler(handler);
                getNodeManager().addNode(node);
                if (parent != null) {
                    parent.addReference(new Reference(parent.getNodeId(), NodeIds.HasComponent, nodeId.expanded(),
                        true));
                    endpointSnapshot.put("object_node_id", parent.getNodeId().toParseableString());
                } else {
                    NodeId owner = endpointParentNodeId != null ? endpointParentNodeId
                        : NodeIds.ObjectsFolder;
                    node.addReference(new Reference(nodeId, NodeIds.HasComponent, owner.expanded(),
                        false));
                    endpointSnapshot.put("object_node_id", owner.toParseableString());
                }
                endpointSnapshot.put("input_arguments", argumentsToSnapshot(handler.getInputArguments()));
                endpointSnapshot.put("output_arguments", argumentsToSnapshot(handler.getOutputArguments()));
                return endpoint;
            }

            NodeId dataType = dataTypeNodeId(spec.get("data_type"));
            int valueRank = intValue(spec.get("value_rank"), -1);
            List<Object> declaredDirections = asList(spec.get("directions"));
            boolean writable = boolValue(spec.get("writable"), declaredDirections.contains("write"));
            boolean historizing = boolValue(spec.get("historizing"), declaredDirections.contains("history-read"));
            int accessLevel = writable ? 3 : 1;
            if (historizing) {
                accessLevel |= 4;
            }
            Object initialValue = spec.containsKey("value") ? spec.get("value")
                : spec.containsKey("default_value") ? spec.get("default_value") : defaultValue(dataType);

            UaVariableNode node = UaVariableNode.build(getNodeContext(), builder -> builder
                .setNodeId(nodeId)
                .setBrowseName(new QualifiedName(idx, localName))
                .setDisplayName(LocalizedText.english(displayName))
                .setDataType(dataType)
                .setTypeDefinition(NodeIds.BaseDataVariableType)
                .build());
            node.setValueRank(valueRank);
            node.setAccessLevel(UByte.valueOf(accessLevel));
            node.setUserAccessLevel(UByte.valueOf(accessLevel));
            node.setHistorizing((accessLevel & 4) != 0);
            node.setValue(new DataValue(variantFor(dataType, initialValue), StatusCode.GOOD,
                new DateTime(Instant.now())));
            getNodeManager().addNode(node);
            if (parent != null) {
                parent.addOrganizes(node);
            } else if (endpointParentNodeId != null) {
                // a node under another endpoint is a component of it; Organizes has an Object source
                node.addReference(new Reference(nodeId, NodeIds.HasComponent,
                    endpointParentNodeId.expanded(), false));
            } else {
                node.addReference(new Reference(nodeId, NodeIds.Organizes, NodeIds.ObjectsFolder.expanded(),
                    false));
            }

            List<Object> directions = new ArrayList<>();
            directions.add("read");
            directions.add("observe");
            if (writable) {
                directions.add("write");
            }
            if (historizing) {
                directions.add("history-read");
            }
            endpointSnapshot.put("data_type", DataTypeNames.canonical(dataType));
            endpointSnapshot.put("value_rank", valueRank);
            endpointSnapshot.put("array_dimensions", null);
            endpointSnapshot.put("access_level", accessLevel);
            endpointSnapshot.put("user_access_level", accessLevel);
            endpointSnapshot.put("readable", true);
            endpointSnapshot.put("writable", writable);
            endpointSnapshot.put("user_writable", writable);
            endpointSnapshot.put("directions", directions);
            endpointSnapshot.put("historizing", historizing);
            endpointSnapshot.put("minimum_sampling_interval", 0.0);

            return new Endpoint(endpointId, nodeId, localName, displayName, false, writable, dataType,
                valueRank, DataTypeNames.scalarName(dataType), historizing, node, endpointSnapshot);
        }

        private UaFolderNode folderFor(int idx, Map<String, UaFolderNode> folders, RootConfig rootConfig,
                Map<String, NodeId> endpointNodeIds, String path) {
            UaFolderNode existing = folders.get(path);
            if (existing != null) {
                return existing;
            }

            String parentPath = "";
            String local = path;
            int slash = path.lastIndexOf('/');
            if (slash >= 0) {
                parentPath = path.substring(0, slash);
                local = path.substring(slash + 1);
            }
            // as in buildEndpoint(): an endpoint at the containing path is the containing node, so the
            // folder chain stops there instead of duplicating it as a folder
            NodeId endpointParentNodeId = parentPath.isEmpty() ? null : endpointNodeIds.get(parentPath);
            UaFolderNode parent = parentPath.isEmpty() || endpointParentNodeId != null ? null
                : folderFor(idx, folders, rootConfig, endpointNodeIds, parentPath);
            NodeId folderNodeId = rootConfig != null && path.equals(rootConfig.localPath)
                ? rootConfig.materializedNodeId : new NodeId(idx, "folder:" + path);
            UaFolderNode folder = new UaFolderNode(getNodeContext(),
                folderNodeId,
                new QualifiedName(idx, local),
                LocalizedText.english(local));
            getNodeManager().addNode(folder);
            if (parent != null) {
                parent.addOrganizes(folder);
            } else {
                NodeId owner = endpointParentNodeId != null ? endpointParentNodeId
                    : NodeIds.ObjectsFolder;
                folder.addReference(new Reference(folder.getNodeId(),
                    endpointParentNodeId != null ? NodeIds.HasComponent : NodeIds.Organizes,
                    owner.expanded(), false));
            }
            folders.put(path, folder);
            return folder;
        }
    }

    private final class MethodHandler extends AbstractMethodInvocationHandler {
        private final Endpoint endpoint;
        private final Argument[] inputArguments;
        private final Argument[] outputArguments;

        MethodHandler(UaMethodNode node, Endpoint endpoint, Map<String, Object> spec) {
            super(node);
            this.endpoint = endpoint;
            this.inputArguments = argumentsFromSpec(spec.get("input_arguments"));
            this.outputArguments = argumentsFromSpec(spec.get("output_arguments"));
        }

        @Override public Argument[] getInputArguments() {
            return inputArguments;
        }

        @Override public Argument[] getOutputArguments() {
            return outputArguments;
        }

        @Override protected Variant[] invoke(InvocationContext context, Variant[] inputs) throws UaException {
            StatusCode auth = authorize("call", endpoint);
            if (auth.isBad()) {
                throw new UaException(auth);
            }
            try {
                Hash info = endpointInfo(endpoint);
                List<Object> args = new ArrayList<>();
                for (Variant input : inputs) {
                    args.add(ValueCodec.readVariant(input));
                }
                info.put("arguments", args);
                Hash rv = invokeCallback("call", info);
                StatusCode status = statusFromCallback(rv, StatusCode.GOOD);
                if (status.isBad()) {
                    throw new UaException(status);
                }
                List<Object> outputs = rv != null && rv.containsKey("output_arguments")
                    ? asList(rv.get("output_arguments")) : Collections.emptyList();
                Variant[] variants = new Variant[outputArguments.length];
                for (int i = 0; i < variants.length; ++i) {
                    Object value = i < outputs.size() ? outputs.get(i) : null;
                    variants[i] = variantFor(outputArguments[i].getDataType(), value);
                }
                return variants;
            } catch (UaException e) {
                throw e;
            } catch (Throwable t) {
                throw new UaException(StatusCodes.Bad_InternalError, t);
            }
        }
    }

    /**
     * The identity an endpoint spec gets when it is materialized.
     *
     * <p>It is resolved for every spec before any node is built, because a node's containing node may be
     * another endpoint that has not been materialized yet.
     */
    private static final class EndpointIdentity {
        final boolean method;
        final String localName;

        /** The unqualified browse path of the containing node, empty for a node at the browse root. */
        final String parentPath;

        /** The unqualified browse path of the node itself. */
        final String localPath;

        /** The namespace-qualified browse path the materialized node reports. */
        final String browsePath;

        final String endpointId;
        final NodeId nodeId;

        EndpointIdentity(boolean method, String localName, String parentPath, String browsePath,
                String endpointId, NodeId nodeId) {
            this.method = method;
            this.localName = localName;
            this.parentPath = parentPath;
            this.localPath = parentPath.isEmpty() ? localName : parentPath + "/" + localName;
            this.browsePath = browsePath;
            this.endpointId = endpointId;
            this.nodeId = nodeId;
        }
    }

    private static final class Endpoint {
        final String endpointId;
        final NodeId nodeId;
        final String localName;
        final String displayName;
        final boolean method;
        final boolean writable;
        final NodeId dataType;
        final int valueRank;
        final String dataTypeName;
        final boolean historizing;
        final UaVariableNode node;
        final Hash snapshot;

        Endpoint(String endpointId, NodeId nodeId, String localName, String displayName, boolean method,
                boolean writable, NodeId dataType, int valueRank, String dataTypeName,
                boolean historizing, UaVariableNode node, Hash snapshot) {
            this.endpointId = endpointId;
            this.nodeId = nodeId;
            this.localName = localName;
            this.displayName = displayName;
            this.method = method;
            this.writable = writable;
            this.dataType = dataType;
            this.valueRank = valueRank;
            this.dataTypeName = dataTypeName;
            this.historizing = historizing;
            this.node = node;
            this.snapshot = snapshot;
        }
    }

    private static final class RootConfig {
        final String localPath;
        final NodeId materializedNodeId;
        final String materializedBrowsePath;

        RootConfig(String localPath, NodeId materializedNodeId, String materializedBrowsePath) {
            this.localPath = localPath;
            this.materializedNodeId = materializedNodeId;
            this.materializedBrowsePath = materializedBrowsePath;
        }
    }

    private void callbackOnly(String operation, Endpoint endpoint, Object... pairs) {
        if (callback == null) {
            return;
        }
        try {
            Hash info = endpoint != null ? endpointInfo(endpoint) : new Hash();
            for (int i = 0; i + 1 < pairs.length; i += 2) {
                info.put(String.valueOf(pairs[i]), pairs[i + 1]);
            }
            invokeCallback(operation, info);
        } catch (Throwable ignored) {
            // Runtime callbacks must not escape into Milo service threads.
        }
    }

    private static String endpointLocalName(Map<String, Object> spec) {
        String browseName = stringValue(spec.get("browse_name"), null);
        if (browseName != null && !browseName.isEmpty()) {
            return stripQualifiedName(browseName);
        }
        String browsePath = stringValue(spec.get("browse_path"), null);
        if (browsePath != null && !browsePath.isEmpty()) {
            String[] parts = browsePath.split("/");
            for (int i = parts.length - 1; i >= 0; --i) {
                if (!parts[i].isEmpty()) {
                    return stripQualifiedName(parts[i]);
                }
            }
        }
        String nodeId = stringValue(spec.get("node_id"), null);
        if (nodeId != null) {
            int s = nodeId.indexOf(";s=");
            if (s >= 0) {
                return nodeId.substring(s + 3);
            }
        }
        return stringValue(spec.get("endpoint_id"), "Endpoint");
    }

    private static String parentPath(Map<String, Object> spec) {
        String browsePath = stringValue(spec.get("browse_path"), null);
        if (browsePath == null || browsePath.isEmpty()) {
            return "";
        }
        List<String> local = localBrowsePathParts(browsePath);
        if (local.size() <= 1) {
            return "";
        }
        return String.join("/", local.subList(0, local.size() - 1));
    }

    private static RootConfig rootConfigFor(int idx, Map<String, Object> snapshot) {
        if (snapshot == null) {
            return null;
        }
        String rootNodeId = stringValue(snapshot.get("root_node_id"), null);
        String rootBrowsePath = stringValue(snapshot.get("root_browse_path"), null);
        if (rootNodeId == null || rootNodeId.isEmpty() || rootBrowsePath == null
                || rootBrowsePath.isEmpty()) {
            return null;
        }

        List<String> local = localBrowsePathParts(rootBrowsePath);
        if (local.isEmpty()) {
            throw new IllegalArgumentException("schema root_browse_path has no local path: " + rootBrowsePath);
        }
        NodeId materializedNodeId = configuredNodeIdFor(idx, rootNodeId);
        if (materializedNodeId == null) {
            throw new IllegalArgumentException("schema root_node_id is not supported: " + rootNodeId);
        }
        String localPath = String.join("/", local);
        return new RootConfig(localPath, materializedNodeId, qualifiedBrowsePath(idx, local));
    }

    private static List<String> localBrowsePathParts(String browsePath) {
        List<String> local = new ArrayList<>();
        for (String part : browsePath.split("/")) {
            if (!part.isEmpty()) {
                local.add(stripQualifiedName(part));
            }
        }
        return local;
    }

    private static String qualifiedBrowsePath(int idx, List<String> localParts) {
        StringBuilder rv = new StringBuilder();
        for (String part : localParts) {
            if (!part.isEmpty()) {
                rv.append('/').append(idx).append(':').append(part);
            }
        }
        return rv.length() == 0 ? "/" : rv.toString();
    }

    private static String actualBrowsePath(int idx, String parentPath, String localName) {
        StringBuilder rv = new StringBuilder();
        if (parentPath != null && !parentPath.isEmpty()) {
            for (String part : parentPath.split("/")) {
                if (!part.isEmpty()) {
                    rv.append('/').append(idx).append(':').append(part);
                }
            }
        }
        rv.append('/').append(idx).append(':').append(localName);
        return rv.toString();
    }

    private static String stripQualifiedName(String name) {
        int colon = name.indexOf(':');
        return colon >= 0 ? name.substring(colon + 1) : name;
    }

    private static NodeId nodeIdFor(int idx, Map<String, Object> spec, String localName,
            String endpointId, boolean method) {
        String nodeId = stringValue(spec.get("node_id"), null);
        NodeId configuredNodeId = configuredNodeIdFor(idx, nodeId);
        if (configuredNodeId != null) {
            return configuredNodeId;
        }
        return new NodeId(idx, (method ? "method:" : "var:") + localName + ":" + endpointId);
    }

    private static NodeId configuredNodeIdFor(int idx, String nodeId) {
        if (nodeId == null) {
            return null;
        }
        int s = nodeId.indexOf(";s=");
        if (s >= 0) {
            return new NodeId(idx, nodeId.substring(s + 3));
        }
        int i = nodeId.indexOf(";i=");
        if (i >= 0) {
            try {
                return new NodeId(idx, UInteger.valueOf(Long.parseLong(nodeId.substring(i + 3))));
            } catch (NumberFormatException ignored) {
                return null;
            }
        }
        return null;
    }

    private static Argument[] argumentsFromSpec(Object spec) {
        List<Object> list = asList(spec);
        Argument[] rv = new Argument[list.size()];
        for (int i = 0; i < list.size(); ++i) {
            Map<String, Object> arg = asMap(list.get(i));
            String name = arg != null ? stringValue(arg.get("name"), "arg" + i) : "arg" + i;
            String desc = arg != null ? stringValue(arg.get("description"), name) : name;
            NodeId dataType = arg != null ? dataTypeNodeId(arg.get("data_type")) : NodeIds.String;
            int valueRank = arg != null ? intValue(arg.get("value_rank"), -1) : -1;
            rv[i] = new Argument(name, dataType, valueRank, null, LocalizedText.english(desc));
        }
        return rv;
    }

    private static List<Object> argumentsToSnapshot(Argument[] args) {
        List<Object> rv = new ArrayList<>(args.length);
        for (Argument arg : args) {
            Hash h = new Hash();
            h.put("name", arg.getName());
            h.put("description", arg.getDescription() != null ? arg.getDescription().getText() : null);
            h.put("data_type", DataTypeNames.canonical(arg.getDataType()));
            h.put("value_rank", arg.getValueRank());
            rv.add(h);
        }
        return rv;
    }

    private static Variant variantFor(Endpoint endpoint, Object value) {
        return variantFor(endpoint.dataType, value);
    }

    private static Variant variantFor(NodeId dataType, Object value) {
        String name = DataTypeNames.scalarName(dataType);
        if (name != null) {
            return ValueCodec.toVariant(value, name);
        }
        return new Variant(value);
    }

    private static NodeId dataTypeNodeId(Object dataType) {
        return dataType != null ? DataTypeNames.toNodeId(String.valueOf(dataType)) : NodeIds.String;
    }

    private static Object defaultValue(NodeId dataType) {
        String name = DataTypeNames.scalarName(dataType);
        if (name == null) {
            return null;
        }
        switch (name) {
            case "Boolean": return Boolean.FALSE;
            case "Float":
            case "Double": return 0.0;
            case "String": return "";
            case "ByteString": return new byte[0];
            default: return 0L;
        }
    }

    private static String stringValue(Object value, String defaultValue) {
        return value != null ? String.valueOf(value) : defaultValue;
    }

    private static int intValue(Object value, int defaultValue) {
        return value instanceof Number ? ((Number) value).intValue() : defaultValue;
    }

    private static boolean boolValue(Object value, boolean defaultValue) {
        return value instanceof Boolean ? (Boolean) value : defaultValue;
    }

    private static DataValue goodDataValue(Variant variant) {
        return new DataValue(variant, StatusCode.GOOD, DateTime.now());
    }

    private static DataValue statusDataValue(StatusCode status) {
        return new DataValue(Variant.NULL_VALUE, status, DateTime.now());
    }

    private static DataValue ensureStatus(DataValue value) {
        if (value == null) {
            return statusDataValue(new StatusCode(StatusCodes.Bad_NoValue));
        }
        if (value.getStatusCode() != null) {
            return value;
        }
        DateTime sourceTime = value.getSourceTime() != null ? value.getSourceTime() : DateTime.now();
        DateTime serverTime = value.getServerTime() != null ? value.getServerTime() : sourceTime;
        return new DataValue(value.getValue(), StatusCode.GOOD, sourceTime, serverTime);
    }

    private List<DataValue> historySnapshot(NodeId nodeId) {
        Deque<DataValue> values = namespace.history.get(nodeId);
        if (values == null) {
            return Collections.emptyList();
        }
        synchronized (values) {
            List<DataValue> snapshot = new ArrayList<>(values.size());
            for (DataValue value : values) {
                snapshot.add(ensureStatus(value));
            }
            return snapshot;
        }
    }

    private void addHistory(Endpoint endpoint, DataValue value) {
        if (!endpoint.historizing || maxHistoryValues == 0) {
            return;
        }
        Deque<DataValue> values = namespace.history.computeIfAbsent(endpoint.nodeId, k -> new ArrayDeque<>());
        synchronized (values) {
            while (values.size() >= maxHistoryValues) {
                values.removeFirst();
            }
            values.addLast(ensureStatus(value));
        }
    }
}

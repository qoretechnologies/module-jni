/*  QoreOpcUaTestServer.java Copyright 2026 Qore Technologies, s.r.o.

    Deterministic in-process OPC UA test server (Eclipse Milo 1.1.4) for the OpcUaDataProvider
    integration tests. Exposes a fixed custom namespace with typed variables (including a writable
    UInt16) so client read/write/browse/attribute behavior can be verified deterministically.

    This is test infrastructure; it is not part of the shipped module.
*/

package org.qore.opcua.test;

import java.net.InetSocketAddress;
import java.nio.channels.ServerSocketChannel;
import java.security.GeneralSecurityException;
import java.security.KeyPair;
import java.security.KeyStore;
import java.security.PrivateKey;
import java.security.cert.Certificate;
import java.security.cert.X509Certificate;
import java.util.Arrays;
import java.util.LinkedHashSet;
import java.util.Set;
import java.util.concurrent.CopyOnWriteArrayList;

import io.netty.bootstrap.ServerBootstrap;
import io.netty.channel.ChannelInitializer;
import io.netty.channel.group.ChannelGroup;
import io.netty.channel.group.DefaultChannelGroup;
import io.netty.channel.socket.SocketChannel;
import io.netty.channel.socket.nio.NioServerSocketChannel;
import io.netty.util.concurrent.GlobalEventExecutor;
import org.bouncycastle.asn1.x500.X500Name;
import org.eclipse.milo.opcua.sdk.server.OpcUaServer;
import org.eclipse.milo.opcua.sdk.server.OpcUaServerConfig;
import org.eclipse.milo.opcua.sdk.server.EndpointConfig;
import org.eclipse.milo.opcua.sdk.server.ManagedNamespaceWithLifecycle;
import org.eclipse.milo.opcua.sdk.server.Lifecycle;
import org.eclipse.milo.opcua.sdk.server.identity.AnonymousIdentityValidator;
import org.eclipse.milo.opcua.sdk.server.identity.CompositeValidator;
import org.eclipse.milo.opcua.sdk.server.identity.IdentityValidator;
import org.eclipse.milo.opcua.sdk.server.identity.UsernameIdentityValidator;
import org.eclipse.milo.opcua.sdk.server.nodes.UaFolderNode;
import org.eclipse.milo.opcua.sdk.server.nodes.UaVariableNode;
import org.eclipse.milo.opcua.sdk.server.nodes.UaMethodNode;
import org.eclipse.milo.opcua.sdk.server.methods.AbstractMethodInvocationHandler;
import org.eclipse.milo.opcua.stack.core.types.structured.Argument;
import org.eclipse.milo.opcua.stack.core.NodeIds;
import org.eclipse.milo.opcua.stack.core.security.CertificateFactory;
import org.eclipse.milo.opcua.stack.core.security.DefaultApplicationGroup;
import org.eclipse.milo.opcua.stack.core.security.DefaultCertificateManager;
import org.eclipse.milo.opcua.stack.core.security.MemoryCertificateQuarantine;
import org.eclipse.milo.opcua.stack.core.security.MemoryCertificateStore;
import org.eclipse.milo.opcua.stack.core.security.MemoryTrustListManager;
import org.eclipse.milo.opcua.stack.core.security.SecurityPolicy;
import org.eclipse.milo.opcua.stack.core.transport.TransportProfile;
import org.eclipse.milo.opcua.stack.core.types.builtin.DataValue;
import org.eclipse.milo.opcua.stack.core.types.builtin.LocalizedText;
import org.eclipse.milo.opcua.stack.core.types.builtin.NodeId;
import org.eclipse.milo.opcua.stack.core.types.builtin.QualifiedName;
import org.eclipse.milo.opcua.stack.core.types.builtin.Variant;
import org.eclipse.milo.opcua.stack.core.types.builtin.unsigned.UShort;
import org.eclipse.milo.opcua.stack.core.types.builtin.unsigned.UByte;
import org.eclipse.milo.opcua.stack.core.types.enumerated.MessageSecurityMode;
import org.eclipse.milo.opcua.stack.core.types.enumerated.UserTokenType;
import org.eclipse.milo.opcua.stack.core.types.structured.UserTokenPolicy;
import org.eclipse.milo.opcua.stack.transport.server.OpcServerTransport;
import org.eclipse.milo.opcua.stack.transport.server.ServerApplicationContext;
import org.eclipse.milo.opcua.stack.transport.server.tcp.OpcTcpServerTransportConfig;
import org.eclipse.milo.opcua.stack.transport.server.uasc.UascServerHelloHandler;
import org.eclipse.milo.opcua.sdk.server.items.DataItem;
import org.eclipse.milo.opcua.sdk.server.items.MonitoredItem;
import org.eclipse.milo.opcua.sdk.server.util.SubscriptionModel;
import org.eclipse.milo.opcua.sdk.server.AddressSpace.HistoryReadContext;
import org.eclipse.milo.opcua.stack.core.encoding.EncodingContext;
import org.eclipse.milo.opcua.stack.core.types.builtin.ByteString;
import org.eclipse.milo.opcua.stack.core.types.builtin.DateTime;
import org.eclipse.milo.opcua.stack.core.types.builtin.ExtensionObject;
import org.eclipse.milo.opcua.stack.core.types.builtin.StatusCode;
import org.eclipse.milo.opcua.stack.core.types.enumerated.TimestampsToReturn;
import org.eclipse.milo.opcua.stack.core.types.structured.HistoryData;
import org.eclipse.milo.opcua.stack.core.types.structured.HistoryReadDetails;
import org.eclipse.milo.opcua.stack.core.types.structured.HistoryReadResult;
import org.eclipse.milo.opcua.stack.core.types.structured.HistoryReadValueId;
import java.time.Instant;
import java.util.ArrayList;
import java.util.List;

/** A minimal, deterministic Milo 1.1.4 OPC UA test server. */
public class QoreOpcUaTestServer {
    /** Namespace URI for the custom test address space. */
    public static final String NAMESPACE_URI = "urn:qore:opcua:test";

    private final OpcUaServer server;
    private final int port;
    private final ServerSocketChannel listener;
    private final TestNamespace namespace;
    // the logins with a user name that the server got, as "<user>/<password>"
    private final List<String> logins = new CopyOnWriteArrayList<>();

    /** Reserves an OS-assigned port until the server is stopped. */
    public QoreOpcUaTestServer() throws Exception {
        this(0);
    }

    /** A zero port lets the OS choose a free port; an explicit port must be available. */
    public QoreOpcUaTestServer(int port) throws Exception {
        this(port, null, "None/None", null, "127.0.0.1");
    }

    /** A server that takes a user name and a password as well as an anonymous login.

        @param keyStore the path of a key store of {@link QoreOpcUaTestPki} with the certificate of the server
        @param endpoints the security of the endpoints, as {@code <policy>/<mode>} separated by commas
        @param tokenPolicy the name of the security policy that encrypts the password; null means the one of the
        endpoint
        @param hostname the host that the server names in its endpoints
    */
    public QoreOpcUaTestServer(String keyStore, String endpoints, String tokenPolicy, String hostname)
            throws Exception {
        this(0, keyStore, endpoints, tokenPolicy, hostname);
    }

    private QoreOpcUaTestServer(int port, String keyStore, String endpoints, String tokenPolicy, String hostname)
            throws Exception {
        listener = ServerSocketChannel.open();
        try {
            listener.bind(new InetSocketAddress("127.0.0.1", port));
            this.port = ((InetSocketAddress) listener.getLocalAddress()).getPort();
            server = createServer(keyStore, endpoints, tokenPolicy, hostname);
            namespace = new TestNamespace(server);
            namespace.startup();
        } catch (Exception | Error e) {
            listener.close();
            throw e;
        }
    }

    private OpcUaServer createServer(String keyStore, String endpoints, String tokenPolicy, String hostname)
            throws Exception {
        MemoryCertificateQuarantine quarantine = new MemoryCertificateQuarantine();
        DefaultCertificateManager certificateManager;
        X509Certificate certificate = null;
        IdentityValidator validator = AnonymousIdentityValidator.INSTANCE;
        if (keyStore == null) {
            certificateManager = new DefaultCertificateManager(quarantine);
        } else {
            KeyStore store = QoreOpcUaTestPki.read(keyStore);
            certificate = (X509Certificate) store.getCertificate("key");
            certificateManager = new DefaultCertificateManager(quarantine, DefaultApplicationGroup.createAndInitialize(
                new MemoryTrustListManager(), new MemoryCertificateStore(), new StoredCertificate(store),
                // the tests are about the check that the client makes
                (chain, uri, hosts) -> { }));
            validator = new CompositeValidator(validator, new UsernameIdentityValidator(challenge -> {
                logins.add(challenge.getUsername() + "/" + challenge.getPassword());
                return true;
            }));
        }

        Set<EndpointConfig> configs = new LinkedHashSet<>();
        for (String security : endpoints.split(",")) {
            String[] names = security.split("/");
            List<UserTokenPolicy> tokens = new ArrayList<>(List.of(OpcUaServerConfig.USER_TOKEN_POLICY_ANONYMOUS));
            if (keyStore != null) {
                // always names the policy: Milo's server decrypts no password if the token policy leaves it out
                tokens.add(new UserTokenPolicy("username", UserTokenType.UserName, null, null,
                    SecurityPolicy.valueOf(tokenPolicy == null ? names[0] : tokenPolicy).getUri()));
            }
            EndpointConfig.Builder endpoint = EndpointConfig.newBuilder()
                .setBindAddress("127.0.0.1")
                .setBindPort(port)
                .setHostname(hostname)
                .setPath("/qore")
                .setSecurityPolicy(SecurityPolicy.valueOf(names[0]))
                .setSecurityMode(MessageSecurityMode.valueOf(names[1]))
                .addTokenPolicies(tokens.toArray(new UserTokenPolicy[0]));
            if (certificate != null) {
                endpoint.setCertificate(certificate);
            }
            configs.add(endpoint.build());
        }
        // a server whose endpoints are all secured answers the unsecured request for its endpoints at a path of its own
        if (configs.stream().noneMatch(c -> c.getSecurityPolicy() == SecurityPolicy.None)) {
            configs.add(EndpointConfig.newBuilder()
                .setBindAddress("127.0.0.1")
                .setBindPort(port)
                .setHostname(hostname)
                .setPath("/qore/discovery")
                .setSecurityPolicy(SecurityPolicy.None)
                .setSecurityMode(MessageSecurityMode.None)
                .addTokenPolicies(OpcUaServerConfig.USER_TOKEN_POLICY_ANONYMOUS)
                .build());
        }

        OpcUaServerConfig config = OpcUaServerConfig.builder()
            .setApplicationName(LocalizedText.english("Qore OPC UA Test Server"))
            .setApplicationUri("urn:qore:opcua:test-server")
            .setProductUri("urn:qore:opcua:test-server")
            .setEndpoints(configs)
            .setCertificateManager(certificateManager)
            .setIdentityValidator(validator)
            .build();

        // Milo's TCP transport cannot adopt a bound socket. Register our reserved listener with
        // Netty and use Milo's normal protocol handler, without a close/rebind race. The actual port
        // is already in the immutable endpoint configuration, including discovery responses.
        return new OpcUaServer(config, transportProfile -> new OpcServerTransport() {
            private final ChannelGroup channels = new DefaultChannelGroup(GlobalEventExecutor.INSTANCE);

            @Override
            public void bind(ServerApplicationContext context, InetSocketAddress address) throws Exception {
                OpcTcpServerTransportConfig transportConfig = OpcTcpServerTransportConfig.newBuilder().build();
                channels.add(new ServerBootstrap()
                    .channelFactory(() -> new NioServerSocketChannel(listener))
                    .group(transportConfig.getEventLoop())
                    .childHandler(new ChannelInitializer<SocketChannel>() {
                        @Override
                        protected void initChannel(SocketChannel channel) {
                            channels.add(channel);
                            channel.pipeline().addLast(new UascServerHelloHandler(
                                transportConfig, context, TransportProfile.TCP_UASC_UABINARY));
                        }
                    })
                    .register().sync().channel());
            }

            @Override
            public void unbind() {
                // each channel's close future is waited for, not the ChannelGroupFuture, which learns of a close
                // completed before it listens only from a task of the event loop, which can be busy (qore#6891)
                List<io.netty.channel.Channel> closing = new ArrayList<>(channels);
                for (io.netty.channel.Channel channel : closing) {
                    channel.close();
                }
                for (io.netty.channel.Channel channel : closing) {
                    channel.closeFuture().awaitUninterruptibly();
                }
            }
        });
    }

    /** Returns the opc.tcp endpoint URL clients should connect to. */
    public String getEndpointUrl() {
        return "opc.tcp://127.0.0.1:" + port + "/qore";
    }

    /** Returns the logins with a user name since the last call, as {@code <user>/<password>}, or an empty string. */
    public String takeLogins() {
        String rv = String.join(",", logins);
        logins.clear();
        return rv;
    }

    /** Returns the port held by the test server, including before startup. */
    public int getPort() {
        return port;
    }

    /** Starts the server (blocks until ready). */
    public void start() throws Exception {
        try {
            server.startup().get();
        } catch (Exception e) {
            try {
                stop();
            } catch (Exception cleanupError) {
                e.addSuppressed(cleanupError);
            }
            throw e;
        }
    }

    /** Stops the server (blocks until shut down). */
    public void stop() throws Exception {
        try {
            namespace.shutdown();
        } finally {
            try {
                server.shutdown().get();
            } finally {
                listener.close();
            }
        }
    }

    /** Gives Milo the certificate of a key store instead of a new one. */
    private record StoredCertificate(KeyStore store) implements CertificateFactory {
        @Override
        public KeyPair createKeyPair(NodeId certificateTypeId) {
            try {
                return new KeyPair(store.getCertificate("key").getPublicKey(),
                    (PrivateKey) store.getKey("key", QoreOpcUaTestPki.PASSWORD.toCharArray()));
            } catch (GeneralSecurityException e) {
                throw new IllegalStateException(e);
            }
        }

        @Override
        public X509Certificate[] createCertificateChain(NodeId certificateTypeId, KeyPair keyPair) {
            try {
                Certificate[] chain = store.getCertificateChain("key");
                return Arrays.copyOf(chain, chain.length, X509Certificate[].class);
            } catch (GeneralSecurityException e) {
                throw new IllegalStateException(e);
            }
        }

        @Override
        public ByteString createSigningRequest(NodeId certificateTypeId, KeyPair keyPair, X500Name subject,
                String applicationUri, List<String> dnsNames, List<String> ipAddresses) {
            throw new UnsupportedOperationException();
        }
    }

    public static void main(String[] args) throws Exception {
        int port = args.length > 0 ? Integer.parseInt(args[0]) : 0;
        QoreOpcUaTestServer s = new QoreOpcUaTestServer(port);
        s.start();
        System.out.println("READY " + s.getEndpointUrl());
        System.out.flush();
        Thread.currentThread().join();
    }

    /** The custom test namespace: a folder with typed variables, a method, and a history node. */
    static class TestNamespace extends ManagedNamespaceWithLifecycle {
        // drives sampling/notification for monitored items so data-change subscriptions fire
        private final SubscriptionModel subscriptionModel;

        TestNamespace(OpcUaServer server) {
            super(server, NAMESPACE_URI);
            subscriptionModel = new SubscriptionModel(server, this);
            getLifecycleManager().addLifecycle(subscriptionModel);
            getLifecycleManager().addLifecycle(new Lifecycle() {
                @Override public void startup() { addNodes(); }
                @Override public void shutdown() {}
            });
        }

        private void addNodes() {
            int idx = getNamespaceIndex().intValue();

            UaFolderNode folder = new UaFolderNode(
                getNodeContext(),
                new NodeId(idx, "TestFolder"),
                new QualifiedName(idx, "TestFolder"),
                LocalizedText.english("TestFolder"));
            getNodeManager().addNode(folder);
            folder.addReference(new org.eclipse.milo.opcua.sdk.core.Reference(
                folder.getNodeId(),
                NodeIds.Organizes,
                NodeIds.ObjectsFolder.expanded(),
                false));

            addVariable(folder, idx, "Int32Var", NodeIds.Int32, new Variant(42), true);
            addVariable(folder, idx, "DoubleVar", NodeIds.Double, new Variant(3.5), false);
            addVariable(folder, idx, "StringVar", NodeIds.String, new Variant("hello"), false);
            addVariable(folder, idx, "BoolVar", NodeIds.Boolean, new Variant(true), false);
            addVariable(folder, idx, "UInt16Var", NodeIds.UInt16, new Variant(UShort.valueOf(7)), true);
            addVariable(folder, idx, "Int64Var", NodeIds.Int64, new Variant(100L), true);
            addVariable(folder, idx, "Int16Var", NodeIds.Int16, new Variant((short) 11), true);
            addVariable(folder, idx, "FloatVar", NodeIds.Float, new Variant(1.5f), true);
            // a historizing variable whose history is served by the historyRead override below;
            // AccessLevel includes CurrentRead (1) + HistoryRead (4)
            UaVariableNode hist = addVariable(folder, idx, "HistoryVar", NodeIds.Int32,
                new Variant(0), false);
            hist.setHistorizing(true);
            hist.setAccessLevel(UByte.valueOf(5));
            hist.setUserAccessLevel(UByte.valueOf(5));

            // a method: Add(a: Int64, b: Int64) -> sum: Int64, owned by the folder
            UaMethodNode addMethod = UaMethodNode.builder(getNodeContext())
                .setNodeId(new NodeId(idx, "Add"))
                .setBrowseName(new QualifiedName(idx, "Add"))
                .setDisplayName(LocalizedText.english("Add"))
                .build();
            AddMethod handler = new AddMethod(addMethod);
            addMethod.setInputArguments(handler.getInputArguments());
            addMethod.setOutputArguments(handler.getOutputArguments());
            addMethod.setInvocationHandler(handler);
            getNodeManager().addNode(addMethod);
            folder.addReference(new org.eclipse.milo.opcua.sdk.core.Reference(
                folder.getNodeId(),
                NodeIds.HasComponent,
                addMethod.getNodeId().expanded(),
                true));
        }

        /** Add(a, b) -> a + b, two Int64 inputs and one Int64 output. */
        static class AddMethod extends AbstractMethodInvocationHandler {
            AddMethod(UaMethodNode node) {
                super(node);
            }

            @Override public Argument[] getInputArguments() {
                return new Argument[] {
                    new Argument("a", NodeIds.Int64, -1, null, LocalizedText.english("first addend")),
                    new Argument("b", NodeIds.Int64, -1, null, LocalizedText.english("second addend")),
                };
            }

            @Override public Argument[] getOutputArguments() {
                return new Argument[] {
                    new Argument("sum", NodeIds.Int64, -1, null, LocalizedText.english("the sum")),
                };
            }

            @Override protected Variant[] invoke(InvocationContext context, Variant[] inputs) {
                long a = (Long) inputs[0].getValue();
                long b = (Long) inputs[1].getValue();
                return new Variant[] { new Variant(a + b) };
            }
        }

        // Subscription hooks delegate to the SubscriptionModel so monitored items are sampled and
        // data-change notifications are delivered to clients.
        @Override public void onDataItemsCreated(List<DataItem> dataItems) {
            subscriptionModel.onDataItemsCreated(dataItems);
        }
        @Override public void onDataItemsModified(List<DataItem> dataItems) {
            subscriptionModel.onDataItemsModified(dataItems);
        }
        @Override public void onDataItemsDeleted(List<DataItem> dataItems) {
            subscriptionModel.onDataItemsDeleted(dataItems);
        }
        @Override public void onMonitoringModeChanged(List<MonitoredItem> monitoredItems) {
            subscriptionModel.onMonitoringModeChanged(monitoredItems);
        }

        // Serves a small canned history for HistoryVar so the client read-history path can be verified.
        @Override public List<HistoryReadResult> historyRead(HistoryReadContext context,
                HistoryReadDetails details, TimestampsToReturn timestamps,
                List<HistoryReadValueId> nodesToRead) {
            EncodingContext ctx = getServer().getStaticEncodingContext();
            NodeId historyNode = new NodeId(getNamespaceIndex(), "HistoryVar");
            List<HistoryReadResult> results = new ArrayList<>();
            for (HistoryReadValueId id : nodesToRead) {
                if (historyNode.equals(id.getNodeId())) {
                    Instant now = Instant.now();
                    DataValue[] values = {
                        new DataValue(new Variant(10), StatusCode.GOOD, new DateTime(now.minusSeconds(30))),
                        new DataValue(new Variant(20), StatusCode.GOOD, new DateTime(now.minusSeconds(20))),
                        new DataValue(new Variant(30), StatusCode.GOOD, new DateTime(now.minusSeconds(10))),
                    };
                    ExtensionObject encoded = ExtensionObject.encode(ctx, new HistoryData(values));
                    results.add(new HistoryReadResult(StatusCode.GOOD, ByteString.NULL_VALUE, encoded));
                } else {
                    results.add(new HistoryReadResult(new StatusCode(0x80340000L),
                        ByteString.NULL_VALUE, null));
                }
            }
            return results;
        }

        private UaVariableNode addVariable(UaFolderNode folder, int idx, String name, NodeId dataType,
                Variant value, boolean writable) {
            UaVariableNode node = new UaVariableNode.UaVariableNodeBuilder(getNodeContext())
                .setNodeId(new NodeId(idx, name))
                .setBrowseName(new QualifiedName(idx, name))
                .setDisplayName(LocalizedText.english(name))
                .setDataType(dataType)
                .setTypeDefinition(NodeIds.BaseDataVariableType)
                .build();
            // AccessLevel bitmask: CurrentRead = 1, CurrentWrite = 2, HistoryRead = 4
            UByte access = UByte.valueOf(writable ? 3 : 1);
            node.setAccessLevel(access);
            node.setUserAccessLevel(access);
            node.setValue(new DataValue(value));
            getNodeManager().addNode(node);
            folder.addOrganizes(node);
            return node;
        }
    }
}

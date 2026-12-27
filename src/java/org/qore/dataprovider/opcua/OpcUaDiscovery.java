/*  OpcUaDiscovery.java Copyright 2026 Qore Technologies, s.r.o.

    Permission is hereby granted, free of charge, to any person obtaining a copy of this software and
    associated documentation files (the "Software"), to deal in the Software without restriction.
    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND.
*/

package org.qore.dataprovider.opcua;

import java.util.ArrayList;
import java.util.HashSet;
import java.util.List;
import java.util.Optional;
import java.util.Set;
import java.util.concurrent.CompletableFuture;
import java.util.concurrent.CompletionException;
import java.util.concurrent.ExecutionException;
import java.util.function.Consumer;
import java.util.function.Function;

import io.netty.channel.Channel;
import io.netty.channel.ChannelPipeline;

import org.eclipse.milo.opcua.sdk.client.DiscoveryClient;
import org.eclipse.milo.opcua.sdk.client.OpcUaClient;
import org.eclipse.milo.opcua.sdk.client.OpcUaClientConfig;
import org.eclipse.milo.opcua.sdk.client.OpcUaClientConfigBuilder;
import org.eclipse.milo.opcua.stack.core.StatusCodes;
import org.eclipse.milo.opcua.stack.core.UaException;
import org.eclipse.milo.opcua.stack.core.security.SecurityPolicy;
import org.eclipse.milo.opcua.stack.core.transport.TransportProfile;
import org.eclipse.milo.opcua.stack.core.types.builtin.unsigned.Unsigned;
import org.eclipse.milo.opcua.stack.core.types.enumerated.MessageSecurityMode;
import org.eclipse.milo.opcua.stack.core.types.structured.EndpointDescription;
import org.eclipse.milo.opcua.stack.core.util.EndpointUtil;
import org.eclipse.milo.opcua.stack.core.util.Lists;
import org.eclipse.milo.opcua.stack.transport.client.tcp.OpcTcpClientTransport;
import org.eclipse.milo.opcua.stack.transport.client.tcp.OpcTcpClientTransportConfig;
import org.eclipse.milo.opcua.stack.transport.client.tcp.OpcTcpClientTransportConfigBuilder;

/** Discovers the endpoints of an OPC UA server so that the caller can bound the discovery with a deadline.

    <p>{@code OpcUaClient.create(String, ...)} discovers the endpoints of the server and waits for them without any
    bound: a server that acknowledges the client's Hello message and then never answers held the caller until the
    client's own request timeout, two minutes later (qore#9331). This class makes the same discovery asynchronously,
    so that the caller waits for {@link #discover()} with its own deadline and calls {@link #close()} when the
    deadline expires, which closes the connection of the discovery that has not completed.</p>

    <p>The connection is closed as a channel of its own: the client's disconnect does not close a channel whose
    connect has not completed (as when the server has not answered the request to open a secure channel), which is
    then held until the client's request timeout.</p>

    <p>As {@code OpcUaClient.create(String, ...)}, a discovery that fails is made once more at the URL with
    {@code /discovery} added, except when it timed out: a server that does not answer at the URL does not answer at
    another path of the same host and port either.</p>
*/
public final class OpcUaDiscovery implements AutoCloseable {
    private final String endpointUrl;
    private final Consumer<OpcTcpClientTransportConfigBuilder> transportConfig;
    private final Object lock = new Object();
    // the client of the attempt in progress, if any; guarded by lock
    private DiscoveryClient client;
    // the open channels of the attempts; guarded by lock
    private final Set<Channel> channels = new HashSet<>();
    // set by close(); guarded by lock
    private boolean closed;
    // the discovery that discover() started, if any
    private volatile CompletableFuture<List<EndpointDescription>> result;

    /** Creates the object for a discovery of the endpoints at the given URL.

        @param endpointUrl the URL of the server's endpoint
        @param transportConfig configures the transport of each connection that the discovery makes
    */
    public OpcUaDiscovery(String endpointUrl, Consumer<OpcTcpClientTransportConfigBuilder> transportConfig) {
        this.endpointUrl = endpointUrl;
        this.transportConfig = transportConfig;
    }

    /** Starts the discovery of the endpoints.

        @return a future that completes with the endpoints of the server, or fails with the error of the discovery
    */
    public CompletableFuture<List<EndpointDescription>> discover() {
        // the configuration of the transport is made once, on the caller's thread, for both attempts: the retry is
        // made on the thread that failed the first attempt
        OpcTcpClientTransportConfigBuilder builder = OpcTcpClientTransportConfig.newBuilder();
        transportConfig.accept(builder);
        // each channel of an attempt is kept until it closes, so that close() can close it
        Consumer<ChannelPipeline> customizer = builder.build().getChannelPipelineCustomizer();
        builder.setChannelPipelineCustomizer(pipeline -> {
            if (customizer != null) {
                customizer.accept(pipeline);
            }
            addChannel(pipeline.channel());
        });
        OpcTcpClientTransportConfig config = builder.build();

        CompletableFuture<List<EndpointDescription>> rv = attempt(endpointUrl, config).exceptionallyCompose(ex -> {
            if (isTimeout(ex) || endpointUrl.endsWith("/discovery")) {
                return CompletableFuture.failedFuture(unwrap(ex));
            }
            StringBuilder sb = new StringBuilder(endpointUrl);
            if (!endpointUrl.endsWith("/")) {
                sb.append('/');
            }
            sb.append("discovery");
            return attempt(sb.toString(), config);
        });
        result = rv;
        return rv;
    }

    /** Closes the connection of a discovery that has not completed; no further attempt is made after it. */
    @Override
    public void close() {
        DiscoveryClient dc;
        List<Channel> open;
        synchronized (lock) {
            closed = true;
            dc = client;
            client = null;
            open = new ArrayList<>(channels);
            channels.clear();
        }
        if (dc != null) {
            dc.disconnectAsync();
        }
        for (Channel channel : open) {
            channel.close();
        }
    }

    /** Returns true if the given error of a discovery is a timeout of the server's answer.

        @param ex the error, also wrapped in a CompletionException or an ExecutionException
        @return true if the error is a timeout of the server's answer
    */
    public static boolean isTimeout(Throwable ex) {
        Throwable cause = unwrap(ex);
        return cause instanceof UaException
            && ((UaException) cause).getStatusCode().getValue() == StatusCodes.Bad_Timeout;
    }

    /** Creates a client for the endpoint that the selector selects from the endpoints that the completed discovery
        gave.

        <p>As {@code OpcUaClient.create(String, ...)} does after its discovery, but the client connects to the host and
        port of the URL that was given for the discovery, also when the server names another address in its endpoints:
        a server often names a host that only its own network knows.</p>

        @param selector selects the endpoint of the client
        @param config configures the client
        @return the client, which is not connected
        @throws UaException if the discovery has not completed with the endpoints, no endpoint is selected, or the
        client cannot be created
    */
    public OpcUaClient createClient(Function<List<EndpointDescription>, Optional<EndpointDescription>> selector,
            Consumer<OpcUaClientConfigBuilder> config) throws UaException {
        CompletableFuture<List<EndpointDescription>> rv = result;
        if (rv == null || !rv.isDone() || rv.isCompletedExceptionally()) {
            throw new UaException(StatusCodes.Bad_InvalidState,
                "the discovery of the endpoints has not completed with the endpoints");
        }
        List<EndpointDescription> endpoints = rv.join();
        EndpointDescription endpoint = selector.apply(endpoints).orElseThrow(
            () -> new UaException(StatusCodes.Bad_ConfigurationError, "no endpoint selected"));

        OpcUaClientConfigBuilder builder = OpcUaClientConfig.builder();
        builder.setEndpoint(withAddressOf(endpointUrl, endpoint));
        builder.setDiscoveryEndpoints(endpoints);
        builder.setSessionEndpointValidationEnabled(false);
        config.accept(builder);
        return OpcUaClient.create(builder.build(), transportConfig);
    }

    /** Returns an endpoint of the server with the host and port of the given URL.

        <p>The path of the endpoint stays, as a server can have several ones. An endpoint without a usable URL gets
        the given URL.</p>

        @param url the URL that the client was given
        @param endpoint an endpoint that the server names
        @return the endpoint for the connection
        @throws UaException the URL has no host
    */
    public static EndpointDescription withAddressOf(String url, EndpointDescription endpoint) throws UaException {
        String host = EndpointUtil.getHost(url);
        if (host == null) {
            throw new UaException(StatusCodes.Bad_TcpEndpointUrlInvalid, "the URL of the server has no host");
        }
        int port = EndpointUtil.getPort(url);
        if (endpoint.getEndpointUrl() != null) {
            EndpointDescription rv = EndpointUtil.updateUrl(endpoint, host, port);
            String updated = rv.getEndpointUrl();
            // a URL that is not understood is not updated
            if (host.equals(EndpointUtil.getHost(updated)) && port == EndpointUtil.getPort(updated)) {
                return rv;
            }
        }
        return new EndpointDescription(url, endpoint.getServer(), endpoint.getServerCertificate(),
            endpoint.getSecurityMode(), endpoint.getSecurityPolicyUri(), endpoint.getUserIdentityTokens(),
            endpoint.getTransportProfileUri(), endpoint.getSecurityLevel());
    }

    private CompletableFuture<List<EndpointDescription>> attempt(String url, OpcTcpClientTransportConfig config) {
        synchronized (lock) {
            if (closed) {
                return CompletableFuture.failedFuture(
                    new UaException(StatusCodes.Bad_Shutdown, "the discovery of the endpoints was closed"));
            }
        }
        String profileUri;
        try {
            profileUri = getProfileUri(url);
        } catch (UaException e) {
            return CompletableFuture.failedFuture(e);
        }
        EndpointDescription discoveryEndpoint = new EndpointDescription(url, null, null, MessageSecurityMode.None,
            SecurityPolicy.None.getUri(), null, profileUri, Unsigned.ubyte(0));

        DiscoveryClient dc = new DiscoveryClient(discoveryEndpoint, new OpcTcpClientTransport(config));
        synchronized (lock) {
            if (closed) {
                return CompletableFuture.failedFuture(
                    new UaException(StatusCodes.Bad_Shutdown, "the discovery of the endpoints was closed"));
            }
            client = dc;
        }

        return dc.connectAsync()
            .thenCompose(c -> c.getEndpoints(url, new String[0], new String[]{profileUri}))
            .whenComplete((response, ex) -> {
                synchronized (lock) {
                    if (client == dc) {
                        client = null;
                    }
                }
                dc.disconnectAsync();
            })
            .thenApply(response -> Lists.ofNullable(response.getEndpoints()));
    }

    // keeps a channel of an attempt until it closes; a channel that is opened after close() is closed at once
    private void addChannel(Channel channel) {
        boolean close;
        synchronized (lock) {
            close = closed;
            if (!close) {
                channels.add(channel);
            }
        }
        if (close) {
            channel.close();
            return;
        }
        channel.closeFuture().addListener(f -> {
            synchronized (lock) {
                channels.remove(channel);
            }
        });
    }

    private static String getProfileUri(String url) throws UaException {
        String scheme = EndpointUtil.getScheme(url);
        switch (scheme == null ? "" : scheme.toLowerCase()) {
            case "opc.tcp":
                return TransportProfile.TCP_UASC_UABINARY.getUri();
            case "http":
            case "https":
            case "opc.http":
            case "opc.https":
                return TransportProfile.HTTPS_UABINARY.getUri();
            case "opc.ws":
            case "opc.wss":
                return TransportProfile.WSS_UASC_UABINARY.getUri();
            default:
                throw new UaException(StatusCodes.Bad_InternalError, "unsupported protocol: " + scheme);
        }
    }

    private static Throwable unwrap(Throwable ex) {
        Throwable cause = ex;
        while ((cause instanceof CompletionException || cause instanceof ExecutionException)
                && cause.getCause() != null) {
            cause = cause.getCause();
        }
        return cause;
    }
}

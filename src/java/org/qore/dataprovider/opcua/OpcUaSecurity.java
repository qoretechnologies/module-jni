/*  OpcUaSecurity.java Copyright 2026 Qore Technologies, s.r.o.

    Permission is hereby granted, free of charge, to any person obtaining a copy of this software and
    associated documentation files (the "Software"), to deal in the Software without restriction.
    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND.
*/

package org.qore.dataprovider.opcua;

import java.io.ByteArrayInputStream;
import java.io.IOException;
import java.security.GeneralSecurityException;
import java.security.Key;
import java.security.KeyPair;
import java.security.KeyStore;
import java.security.PrivateKey;
import java.security.cert.Certificate;
import java.security.cert.X509Certificate;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;
import java.util.Set;

import org.eclipse.milo.opcua.sdk.client.OpcUaClientConfigBuilder;
import org.eclipse.milo.opcua.sdk.client.identity.IdentityProvider;
import org.eclipse.milo.opcua.sdk.client.identity.UsernameProvider;
import org.eclipse.milo.opcua.sdk.client.identity.X509IdentityProvider;
import org.eclipse.milo.opcua.stack.core.StatusCodes;
import org.eclipse.milo.opcua.stack.core.UaException;
import org.eclipse.milo.opcua.stack.core.security.CertificateValidator;
import org.eclipse.milo.opcua.stack.core.security.DefaultClientCertificateValidator;
import org.eclipse.milo.opcua.stack.core.security.MemoryCertificateQuarantine;
import org.eclipse.milo.opcua.stack.core.security.MemoryTrustListManager;
import org.eclipse.milo.opcua.stack.core.security.SecurityPolicy;
import org.eclipse.milo.opcua.stack.core.types.enumerated.MessageSecurityMode;
import org.eclipse.milo.opcua.stack.core.types.structured.EndpointDescription;
import org.eclipse.milo.opcua.stack.core.types.structured.UserTokenPolicy;
import org.eclipse.milo.opcua.stack.core.util.CertificateUtil;
import org.eclipse.milo.opcua.stack.core.util.validation.ValidationCheck;

/** The certificates and the login of Milo clients: the check of the server's certificate, the certificate and the key
    of the client, and the user name provider.

    <p>Milo's own defaults accept every certificate of a server, for the connection as well as for the encryption of the
    password.</p>
*/
public final class OpcUaSecurity {
    private OpcUaSecurity() {
    }

    /** Loads a key store or trust store.

        @param data the content of the store
        @param password the password of the store
        @param type the type of the store (ex: {@code PKCS12})
        @return the store
    */
    public static KeyStore loadStore(byte[] data, String password, String type)
            throws GeneralSecurityException, IOException {
        KeyStore rv = KeyStore.getInstance(type);
        rv.load(new ByteArrayInputStream(data), password.toCharArray());
        return rv;
    }

    /** Returns a validator that accepts every certificate of a server; for clients that are configured so. */
    public static CertificateValidator acceptAll() {
        return new CertificateValidator.InsecureCertificateValidator();
    }

    /** Returns the validator for the certificate of the server with the given URL.

        <p>The certificate must be in the trust store or be issued by a certificate authority in it, be valid now, be
        issued for the application URI of the server and for the host of the URL. The host is the one of the client's
        own configuration: the host that the client library gives to a validator is the one that the server named in its
        answer to the discovery, which nothing protects.</p>

        @param trustStore the trust store
        @param url the URL of the server in the configuration of the client
        @return the validator
        @throws UaException the trust store has no certificate, or none that is self-signed: only such a certificate, of
        a root authority or of the server itself, can end the chain of a certificate that is checked
    */
    public static CertificateValidator checkServer(KeyStore trustStore, String url)
            throws GeneralSecurityException, UaException {
        MemoryTrustListManager trusted = new MemoryTrustListManager();
        for (String alias : Collections.list(trustStore.aliases())) {
            // the entry of a private key is no statement about trust
            if (trustStore.isCertificateEntry(alias)
                    && trustStore.getCertificate(alias) instanceof X509Certificate cert) {
                trusted.addTrustedCertificate(cert);
            }
        }
        if (trusted.getTrustedCertificates().isEmpty()) {
            throw new UaException(StatusCodes.Bad_ConfigurationError, "the trust store has no trusted certificate");
        }
        if (trusted.getTrustedCertificates().stream().noneMatch(OpcUaSecurity::isSelfSigned)) {
            throw new UaException(StatusCodes.Bad_ConfigurationError, "the trust store has no self-signed certificate, "
                + "so no certificate of a server can be verified; it must have the certificate of the root certificate "
                + "authority, also if it has the one of an intermediate authority or of the server, or the certificate "
                + "of the server if that is self-signed");
        }
        CertificateValidator validator = new DefaultClientCertificateValidator(trusted,
            Set.of(ValidationCheck.HOSTNAME, ValidationCheck.VALIDITY, ValidationCheck.APPLICATION_URI),
            new MemoryCertificateQuarantine());
        String host = getHost(url);
        return (chain, applicationUri, hosts) -> {
            try {
                validator.validateCertificateChain(chain, applicationUri, new String[] {host});
            } catch (UaException e) {
                throw new UaException(e.getStatusCode().getValue(), "the certificate of the server \"" + host
                    + "\" is not accepted: " + e.getMessage(), e);
            }
        };
    }

    // the names are enough to tell what is missing; the validator checks the signatures
    private static boolean isSelfSigned(X509Certificate cert) {
        return cert.getSubjectX500Principal().equals(cert.getIssuerX500Principal());
    }

    /** Gives the client its application certificate and private key.

        Every security policy but {@code None} needs them.

        @param cfg the configuration of the client
        @param entry the certificate and the key of the client
        @param setApplicationUri if true, the application URI of the client is the one in the certificate, if any;
        servers refuse a client whose application URI is another one
    */
    public static void setClientCertificate(OpcUaClientConfigBuilder cfg, KeyEntry entry, boolean setApplicationUri) {
        cfg.setKeyPair(new KeyPair(entry.chain[0].getPublicKey(), entry.key));
        cfg.setCertificate(entry.chain[0]);
        cfg.setCertificateChain(entry.chain);
        if (setApplicationUri) {
            CertificateUtil.getSanUri(entry.chain[0]).ifPresent(cfg::setApplicationUri);
        }
    }

    /** Returns the identity provider for a login with the certificate in the given key store.

        @param entry the certificate and the key of the client
    */
    public static IdentityProvider certificateLogin(KeyEntry entry) {
        return new X509IdentityProvider(entry.chain[0], entry.key);
    }

    /** Returns the identity provider for a login with a user name and a password.

        <p>A server names the ways in which it takes a password; one that encrypts the password is preferred.</p>

        @param username the user name
        @param password the password
        @param validator the validator for the certificate that the password is encrypted for on a connection with the
        security policy {@code None}; with every other policy, the connection has checked the certificate
        @param requireEncryption if true, the password is not sent if neither the server's way to take it nor the
        connection encrypts it
    */
    public static IdentityProvider usernameLogin(String username, String password, CertificateValidator validator,
            boolean requireEncryption) {
        return (endpoint, nonce) -> new UsernameProvider(username, password, validator, policies -> {
            for (UserTokenPolicy policy : policies) {
                if (isEncrypted(endpoint, policy)) {
                    return policy;
                }
            }
            if (requireEncryption && endpoint.getSecurityMode() != MessageSecurityMode.SignAndEncrypt) {
                throw new IllegalStateException("the server takes the password only without encryption, and the "
                    + "connection is not encrypted; the login is not sent");
            }
            return policies.get(0);
        }).getIdentityToken(endpoint, nonce);
    }

    // a token policy without a security policy of its own has the one of the endpoint
    private static boolean isEncrypted(EndpointDescription endpoint, UserTokenPolicy policy) {
        String uri = policy.getSecurityPolicyUri();
        if (uri == null || uri.isEmpty()) {
            uri = endpoint.getSecurityPolicyUri();
        }
        return !SecurityPolicy.None.getUri().equals(uri);
    }

    /** The private key of a client with its certificate, which is the first one of the chain. */
    public record KeyEntry(PrivateKey key, X509Certificate[] chain) {
    }

    /** Returns the private key and the certificate in a key store.

        @param keyStore the key store of the client
        @param password the password of the key in the store
        @throws UaException the key store has no private key with a certificate
    */
    public static KeyEntry getKeyEntry(KeyStore keyStore, String password)
            throws GeneralSecurityException, UaException {
        List<String> aliases = Collections.list(keyStore.aliases());
        for (String alias : aliases) {
            if (!keyStore.isKeyEntry(alias)) {
                continue;
            }
            Key key = keyStore.getKey(alias, password.toCharArray());
            Certificate[] chain = keyStore.getCertificateChain(alias);
            if (key instanceof PrivateKey privateKey && chain != null && chain.length > 0
                    && Arrays.stream(chain).allMatch(X509Certificate.class::isInstance)) {
                return new KeyEntry(privateKey, Arrays.copyOf(chain, chain.length, X509Certificate[].class));
            }
        }
        throw new UaException(StatusCodes.Bad_ConfigurationError,
            "the key store has no private key with an X.509 certificate");
    }

    /** Returns the host of a URL without any user information, port, and brackets of an IPv6 address. */
    public static String getHost(String url) {
        int start = url.indexOf("://");
        String rv = start < 0 ? url : url.substring(start + 3);
        rv = rv.split("[/?#]", 2)[0];
        rv = rv.substring(rv.lastIndexOf('@') + 1);
        if (rv.startsWith("[")) {
            int end = rv.indexOf(']');
            return end < 0 ? rv : rv.substring(1, end);
        }
        int port = rv.lastIndexOf(':');
        return port < 0 ? rv : rv.substring(0, port);
    }
}

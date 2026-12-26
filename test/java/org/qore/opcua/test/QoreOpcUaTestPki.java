/*  QoreOpcUaTestPki.java Copyright 2026 Qore Technologies, s.r.o.

    Certificates for the secure endpoints of the OPC UA test server and for its clients. They are made when a test runs,
    so that no private key is stored and no certificate expires in the source tree.

    This is test infrastructure; it is not part of the shipped module.
*/

package org.qore.opcua.test;

import java.io.OutputStream;
import java.math.BigInteger;
import java.nio.file.Files;
import java.nio.file.Path;
import java.security.KeyPair;
import java.security.KeyPairGenerator;
import java.security.KeyStore;
import java.security.cert.Certificate;
import java.security.cert.X509Certificate;
import java.time.Instant;
import java.time.temporal.ChronoUnit;
import java.util.Date;

import org.bouncycastle.asn1.x500.X500Name;
import org.bouncycastle.asn1.x509.BasicConstraints;
import org.bouncycastle.asn1.x509.ExtendedKeyUsage;
import org.bouncycastle.asn1.x509.Extension;
import org.bouncycastle.asn1.x509.GeneralName;
import org.bouncycastle.asn1.x509.GeneralNames;
import org.bouncycastle.asn1.x509.KeyPurposeId;
import org.bouncycastle.asn1.x509.KeyUsage;
import org.bouncycastle.cert.X509v3CertificateBuilder;
import org.bouncycastle.cert.jcajce.JcaX509CertificateConverter;
import org.bouncycastle.cert.jcajce.JcaX509v3CertificateBuilder;
import org.bouncycastle.operator.jcajce.JcaContentSignerBuilder;

/** A certificate authority of a test, and the certificates that it or their own keys sign. */
public class QoreOpcUaTestPki {
    /** The password of every store. */
    public static final String PASSWORD = "test-only";

    private final KeyPair caKey = newKey();
    private final X509Certificate ca;
    private long serial = 1;

    public QoreOpcUaTestPki(String name) throws Exception {
        X500Name dn = new X500Name("CN=" + name);
        ca = sign(new JcaX509v3CertificateBuilder(dn, BigInteger.ONE, day(-10), day(10), dn, caKey.getPublic())
            .addExtension(Extension.basicConstraints, true, new BasicConstraints(true))
            .addExtension(Extension.keyUsage, true, new KeyUsage(KeyUsage.keyCertSign | KeyUsage.cRLSign)));
    }

    /** Writes a PKCS12 key store with a new key and its certificate.

        @param path the file
        @param address the IP address or the host name in the certificate
        @param applicationUri the application URI in the certificate
        @param issued if true, the certificate is issued by this authority, otherwise it is self-signed
        @param expired if true, the certificate is not valid any more
    */
    public void writeKeyStore(String path, String address, String applicationUri, boolean issued, boolean expired)
            throws Exception {
        KeyPair key = newKey();
        X500Name dn = new X500Name("CN=" + applicationUri.replace(':', '-') + "-" + ++serial);
        X509v3CertificateBuilder builder = new JcaX509v3CertificateBuilder(
            issued ? new X500Name(ca.getSubjectX500Principal().getName()) : dn, BigInteger.valueOf(serial), day(-5),
            day(expired ? -1 : 5), dn, key.getPublic())
            .addExtension(Extension.basicConstraints, true, new BasicConstraints(false))
            .addExtension(Extension.keyUsage, true, new KeyUsage(KeyUsage.digitalSignature | KeyUsage.nonRepudiation
                | KeyUsage.keyEncipherment | KeyUsage.dataEncipherment
                // the certificate of an application that signs it itself has this usage as well (OPC UA part 6)
                | (issued ? 0 : KeyUsage.keyCertSign)))
            .addExtension(Extension.extendedKeyUsage, false, new ExtendedKeyUsage(new KeyPurposeId[] {
                KeyPurposeId.id_kp_serverAuth, KeyPurposeId.id_kp_clientAuth}))
            .addExtension(Extension.subjectAlternativeName, false, new GeneralNames(new GeneralName[] {
                new GeneralName(GeneralName.uniformResourceIdentifier, applicationUri),
                new GeneralName(address.matches("[0-9.]+") ? GeneralName.iPAddress : GeneralName.dNSName, address)}));
        X509Certificate cert = sign(builder, issued ? caKey : key);
        KeyStore store = newStore();
        store.setKeyEntry("key", key.getPrivate(), PASSWORD.toCharArray(),
            issued ? new Certificate[] {cert, ca} : new Certificate[] {cert});
        write(store, path);
    }

    /** Writes a PKCS12 trust store with the certificate of this authority. */
    public void writeTrustStore(String path) throws Exception {
        writeTrustStore(path, ca);
    }

    /** Writes a PKCS12 trust store with the certificate in a key store that {@link #writeKeyStore} wrote. */
    public static void writeTrustStoreFor(String path, String keyStorePath) throws Exception {
        writeTrustStore(path, (X509Certificate) read(keyStorePath).getCertificate("key"));
    }

    static KeyStore read(String path) throws Exception {
        return KeyStore.getInstance(Path.of(path).toFile(), PASSWORD.toCharArray());
    }

    private static void writeTrustStore(String path, X509Certificate cert) throws Exception {
        KeyStore store = newStore();
        store.setCertificateEntry("trusted", cert);
        write(store, path);
    }

    private static KeyStore newStore() throws Exception {
        KeyStore rv = KeyStore.getInstance("PKCS12");
        rv.load(null, null);
        return rv;
    }

    private static void write(KeyStore store, String path) throws Exception {
        try (OutputStream out = Files.newOutputStream(Path.of(path))) {
            store.store(out, PASSWORD.toCharArray());
        }
    }

    private static KeyPair newKey() throws Exception {
        KeyPairGenerator generator = KeyPairGenerator.getInstance("RSA");
        generator.initialize(2048);
        return generator.generateKeyPair();
    }

    private static Date day(int days) {
        return Date.from(Instant.now().plus(days, ChronoUnit.DAYS));
    }

    private X509Certificate sign(X509v3CertificateBuilder builder) throws Exception {
        return sign(builder, caKey);
    }

    private static X509Certificate sign(X509v3CertificateBuilder builder, KeyPair signer) throws Exception {
        return new JcaX509CertificateConverter().getCertificate(
            builder.build(new JcaContentSignerBuilder("SHA256withRSA").build(signer.getPrivate())));
    }
}

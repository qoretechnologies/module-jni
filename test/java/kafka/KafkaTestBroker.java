// Copyright (C) 2026 Qore Technologies, s.r.o.
// SPDX-License-Identifier: MIT

import java.io.DataInputStream;
import java.io.DataOutputStream;
import java.io.File;
import java.io.IOException;
import java.net.InetAddress;
import java.net.ServerSocket;
import java.net.Socket;
import java.nio.ByteBuffer;
import java.nio.file.Files;
import java.nio.file.Path;
import java.security.KeyStore;
import java.security.NoSuchAlgorithmException;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Base64;
import java.util.Collections;
import java.util.Comparator;
import java.util.HashMap;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.zip.CRC32C;

import javax.net.ssl.KeyManagerFactory;
import javax.net.ssl.SSLContext;
import javax.net.ssl.SSLServerSocket;
import javax.net.ssl.SSLSocket;
import javax.net.ssl.TrustManagerFactory;
import javax.security.auth.callback.Callback;
import javax.security.auth.callback.NameCallback;
import javax.security.auth.callback.UnsupportedCallbackException;
import javax.security.auth.login.AppConfigurationEntry;
import javax.security.sasl.SaslServer;

import org.apache.kafka.common.TopicPartition;
import org.apache.kafka.common.Uuid;
import org.apache.kafka.common.compress.Compression;
import org.apache.kafka.common.message.ApiVersionsResponseData;
import org.apache.kafka.common.message.FetchRequestData;
import org.apache.kafka.common.message.FetchResponseData;
import org.apache.kafka.common.message.FindCoordinatorResponseData;
import org.apache.kafka.common.message.HeartbeatResponseData;
import org.apache.kafka.common.message.JoinGroupRequestData;
import org.apache.kafka.common.message.JoinGroupResponseData;
import org.apache.kafka.common.message.LeaveGroupResponseData;
import org.apache.kafka.common.message.ListOffsetsRequestData;
import org.apache.kafka.common.message.ListOffsetsResponseData;
import org.apache.kafka.common.message.MetadataResponseData;
import org.apache.kafka.common.message.OffsetCommitRequestData;
import org.apache.kafka.common.message.OffsetFetchResponseData;
import org.apache.kafka.common.message.SaslAuthenticateResponseData;
import org.apache.kafka.common.message.SaslHandshakeResponseData;
import org.apache.kafka.common.message.SyncGroupRequestData;
import org.apache.kafka.common.message.SyncGroupResponseData;
import org.apache.kafka.common.protocol.ApiKeys;
import org.apache.kafka.common.protocol.ByteBufferAccessor;
import org.apache.kafka.common.protocol.Errors;
import org.apache.kafka.common.header.Header;
import org.apache.kafka.common.header.internals.RecordHeader;
import org.apache.kafka.common.record.TimestampType;
import org.apache.kafka.common.record.internal.CompressionType;
import org.apache.kafka.common.record.internal.DefaultRecordBatch;
import org.apache.kafka.common.record.internal.LegacyRecord;
import org.apache.kafka.common.record.internal.MemoryRecords;
import org.apache.kafka.common.record.internal.MemoryRecordsBuilder;
import org.apache.kafka.common.record.internal.RecordBatch;
import org.apache.kafka.common.record.internal.Records;
import org.apache.kafka.common.record.internal.SimpleRecord;
import org.apache.kafka.common.requests.AbstractRequest;
import org.apache.kafka.common.requests.AbstractResponse;
import org.apache.kafka.common.requests.ApiVersionsResponse;
import org.apache.kafka.common.requests.FetchRequest;
import org.apache.kafka.common.requests.FetchResponse;
import org.apache.kafka.common.requests.FindCoordinatorResponse;
import org.apache.kafka.common.requests.HeartbeatResponse;
import org.apache.kafka.common.requests.JoinGroupRequest;
import org.apache.kafka.common.requests.JoinGroupResponse;
import org.apache.kafka.common.requests.LeaveGroupResponse;
import org.apache.kafka.common.requests.ListOffsetsRequest;
import org.apache.kafka.common.requests.ListOffsetsResponse;
import org.apache.kafka.common.requests.MetadataResponse;
import org.apache.kafka.common.requests.OffsetCommitRequest;
import org.apache.kafka.common.requests.OffsetCommitResponse;
import org.apache.kafka.common.requests.OffsetFetchResponse;
import org.apache.kafka.common.requests.RequestHeader;
import org.apache.kafka.common.requests.RequestUtils;
import org.apache.kafka.common.requests.SaslAuthenticateRequest;
import org.apache.kafka.common.requests.SaslAuthenticateResponse;
import org.apache.kafka.common.requests.SaslHandshakeRequest;
import org.apache.kafka.common.requests.SaslHandshakeResponse;
import org.apache.kafka.common.requests.SyncGroupRequest;
import org.apache.kafka.common.requests.SyncGroupResponse;
import org.apache.kafka.common.security.auth.AuthenticateCallbackHandler;
import org.apache.kafka.common.security.oauthbearer.OAuthBearerValidatorCallback;
import org.apache.kafka.common.security.oauthbearer.internals.OAuthBearerSaslServer;
import org.apache.kafka.common.security.plain.PlainAuthenticateCallback;
import org.apache.kafka.common.security.plain.internals.PlainSaslServer;
import org.apache.kafka.common.security.scram.ScramCredentialCallback;
import org.apache.kafka.common.security.scram.internals.ScramFormatter;
import org.apache.kafka.common.security.scram.internals.ScramMechanism;
import org.apache.kafka.common.security.scram.internals.ScramSaslServer;
import org.apache.kafka.common.utils.ByteUtils;

/** A stand-in for a Kafka broker for tests: one topic, and one consumer group with one member at a time

    It listens on 127.0.0.1 only.  The batches of a partition are given before a consumer is started; a fetch returns
    one batch for each partition, the one with the requested offset, in the order of the partitions.

    It can use TLS and ask for a login: the user "user" with the password "password", or the token "token".
 */
public class KafkaTestBroker {
    private static final String MEMBER = "member-1";

    /** The time in milliseconds after which a fetch with no records is answered
     */
    private static final int EMPTY_FETCH_MS = 50;

    private final ServerSocket server;
    private final String topic;
    private final Uuid topicId = Uuid.randomUuid();
    /** if set, each fetch is answered with this error
     */
    private volatile Errors fetchError = Errors.NONE;
    /** if set, a fetch is not answered before a member leaves the group
     */
    private volatile boolean holdFetches = false;
    private final CountDownLatch fetchArrived = new CountDownLatch(1);
    private final CountDownLatch memberLeft = new CountDownLatch(1);
    /** the batches of each partition by the offset of the first record
     */
    private final List<TreeMap<Long, byte[]>> logs = new ArrayList<>();
    /** the offset after the last record of each partition
     */
    private final List<Long> ends = new ArrayList<>();
    /** the size that is announced for the answer to a request; the answer is never sent
     */
    private final Map<ApiKeys, Integer> announced = Collections.synchronizedMap(new HashMap<>());
    private final Map<Integer, Long> committed = new HashMap<>();
    private final List<Socket> sockets = new ArrayList<>();
    private final boolean login;
    /** what the clients did: the version of TLS, the client certificate, the login, and the requests
     */
    private final List<String> log = Collections.synchronizedList(new ArrayList<>());

    /** Creates the broker with a topic with the given number of partitions
     */
    public KafkaTestBroker(String topic, int partitions) throws IOException {
        this(topic, partitions, new ServerSocket(0, 50, InetAddress.getByName("127.0.0.1")), false);
    }

    /** Creates a broker with one partition that uses TLS and asks for a login if this is wanted

        @param keyStore the PKCS12 file with the key and the certificate for TLS, which is also the only client
        certificate that the broker trusts; empty for no TLS
        @param password the password of the file
        @param clientCert if a client certificate is needed
        @param login if a login is needed
     */
    public static KafkaTestBroker create(String topic, String keyStore, String password, boolean clientCert,
            boolean login) throws Exception {
        InetAddress addr = InetAddress.getByName("127.0.0.1");
        if (keyStore.isEmpty()) {
            return new KafkaTestBroker(topic, 1, new ServerSocket(0, 50, addr), login);
        }
        KeyStore store = KeyStore.getInstance(new File(keyStore), password.toCharArray());
        KeyManagerFactory keys = KeyManagerFactory.getInstance(KeyManagerFactory.getDefaultAlgorithm());
        keys.init(store, password.toCharArray());
        KeyStore trusted = KeyStore.getInstance("PKCS12");
        trusted.load(null, null);
        trusted.setCertificateEntry("client", store.getCertificate(store.aliases().nextElement()));
        TrustManagerFactory trust = TrustManagerFactory.getInstance(TrustManagerFactory.getDefaultAlgorithm());
        trust.init(trusted);
        SSLContext ctx = SSLContext.getInstance("TLS");
        ctx.init(keys.getKeyManagers(), trust.getTrustManagers(), null);
        SSLServerSocket s = (SSLServerSocket)ctx.getServerSocketFactory().createServerSocket(0, 50, addr);
        s.setNeedClientAuth(clientCert);
        return new KafkaTestBroker(topic, 1, s, login);
    }

    /** Writes the certificate of a PKCS12 file, and its key with the certificate, as PEM files for a client
     */
    public static void writePem(String keyStore, String password, String certFile, String keyFile) throws Exception {
        KeyStore store = KeyStore.getInstance(new File(keyStore), password.toCharArray());
        String alias = store.aliases().nextElement();
        String cert = getPem("CERTIFICATE", store.getCertificate(alias).getEncoded());
        Files.writeString(Path.of(certFile), cert);
        Files.writeString(Path.of(keyFile), getPem("PRIVATE KEY", store.getKey(alias, password.toCharArray())
            .getEncoded()) + cert);
    }

    private static String getPem(String type, byte[] data) {
        return "-----BEGIN " + type + "-----\n" + Base64.getMimeEncoder(64, new byte[] {'\n'}).encodeToString(data)
            + "\n-----END " + type + "-----\n";
    }

    private KafkaTestBroker(String topic, int partitions, ServerSocket server, boolean login) {
        this.topic = topic;
        this.server = server;
        this.login = login;
        for (int i = 0; i < partitions; ++i) {
            logs.add(new TreeMap<>());
            ends.add(0L);
        }
        startThread(this::accept);
    }

    public int getPort() {
        return server.getLocalPort();
    }

    /** Adds a batch with a record for each of the values, which are separated by ","
     */
    public synchronized void add(int partition, String values) {
        addBatch(partition, values, false);
    }

    /** Adds a batch whose checksum does not match its records
     */
    public synchronized void addDamaged(int partition, String values) {
        addBatch(partition, values, true);
    }

    private void addBatch(int partition, String values, boolean damaged) {
        String[] list = values.split(",");
        SimpleRecord[] records = new SimpleRecord[list.length];
        for (int i = 0; i < list.length; ++i) {
            records[i] = new SimpleRecord(1L, null, list[i].getBytes());
        }
        long offset = ends.get(partition);
        ByteBuffer buf = MemoryRecords.withRecords(offset, Compression.NONE, records).buffer();
        byte[] batch = new byte[buf.remaining()];
        buf.get(batch);
        if (damaged) {
            // the last byte is the number of headers of the last record
            batch[batch.length - 1] ^= 1;
        }
        logs.get(partition).put(offset, batch);
        ends.set(partition, offset + list.length);
    }

    /** Adds a batch with a record for each of the sizes of the values, which are separated by ","; a value is made of
        one letter, "a" for the first record of the batch

        @param magic the message format: 0, 1 or 2
        @param compression the name of the compression, or "none"
     */
    public synchronized void addSizes(int partition, int magic, String compression, String sizes) {
        int[] list = Arrays.stream(sizes.split(",")).mapToInt(Integer::parseInt).toArray();
        SimpleRecord[] records = new SimpleRecord[list.length];
        for (int i = 0; i < list.length; ++i) {
            byte[] value = new byte[list[i]];
            Arrays.fill(value, (byte)('a' + i % 26));
            records[i] = new SimpleRecord(magic == 0 ? RecordBatch.NO_TIMESTAMP : 1L, null, value);
        }
        long offset = ends.get(partition);
        addBuffer(partition, MemoryRecords.withRecords((byte)magic, offset, Compression.of(compression).build(),
            magic == 0 ? TimestampType.NO_TIMESTAMP_TYPE : TimestampType.CREATE_TIME, records).buffer(), list.length);
    }

    /** Adds a batch with records that have a value with one letter and the given number of headers, each with a key
        with one letter and no value
     */
    public synchronized void addHeaders(int partition, String compression, int headers, int records) {
        Header[] list = new Header[headers];
        Arrays.fill(list, new RecordHeader("h", (byte[])null));
        SimpleRecord[] recs = new SimpleRecord[records];
        Arrays.fill(recs, new SimpleRecord(1L, null, new byte[] {'a'}, list));
        long offset = ends.get(partition);
        addBuffer(partition, MemoryRecords.withRecords(offset, Compression.of(compression).build(), recs).buffer(),
            records);
    }

    /** Adds a batch without compression with one record that has the size -1 and the given number of headers */
    public synchronized void addNegativeSize(int partition, int headers) {
        Header[] list = new Header[headers];
        Arrays.fill(list, new RecordHeader("h", (byte[])null));
        ByteBuffer buf = MemoryRecords.withRecords(ends.get(partition), Compression.NONE,
            new SimpleRecord(1L, null, new byte[] {'a'}, list)).buffer();
        // the size of a small record has one byte, as -1 has
        int size = DefaultRecordBatch.RECORD_BATCH_OVERHEAD;
        if ((buf.get(size) & 0x80) != 0) {
            throw new IllegalArgumentException("the size of the record has more than one byte");
        }
        buf.position(size);
        ByteUtils.writeVarint(-1, buf);
        buf.position(0);
        setChecksum(buf);
        addBuffer(partition, buf, 1);
    }

    /** Adds a batch whose only content is a snappy block that states a size and has no valid data

        @param magic the message format: 0, 1 or 2
        @param form "plain": the block alone; "stream": after the header of a stream; "second": in a second stream,
        after a stream with a valid block
        @param size the size after decompression that the block states
     */
    public synchronized void addSnappyBlock(int partition, int magic, String form, int size) throws IOException {
        ByteBuffer data = ByteBuffer.allocate(100);
        if (!form.equals("plain")) {
            putStreamHeader(data);
        }
        if (form.equals("second")) {
            // a block with one byte: its size, a literal with one byte, and the byte
            data.putInt(3).put(new byte[] {1, 0, 0});
            putStreamHeader(data);
        }
        ByteBuffer block = ByteBuffer.allocate(10);
        ByteUtils.writeUnsignedVarint(size, block);
        // a copy of data that do not exist
        block.put(new byte[] {(byte)0xfe, (byte)0xff, (byte)0xff});
        block.flip();
        if (!form.equals("plain")) {
            data.putInt(block.remaining());
        }
        data.put(block);
        data.flip();
        byte[] value = new byte[data.remaining()];
        data.get(value);

        long offset = ends.get(partition);
        ByteBuffer buf;
        if (magic == 2) {
            int length = DefaultRecordBatch.RECORD_BATCH_OVERHEAD + value.length;
            buf = ByteBuffer.allocate(length);
            buf.position(DefaultRecordBatch.RECORD_BATCH_OVERHEAD);
            buf.put(value);
            buf.position(0);
            DefaultRecordBatch.writeHeader(buf, offset, 0, length, RecordBatch.CURRENT_MAGIC_VALUE,
                CompressionType.SNAPPY, TimestampType.CREATE_TIME, 1L, 1L, RecordBatch.NO_PRODUCER_ID,
                RecordBatch.NO_PRODUCER_EPOCH, RecordBatch.NO_SEQUENCE, false, false, false, 0, 1);
            buf.position(0);
        } else {
            ByteBuffer record = LegacyRecord.create((byte)magic, magic == 0 ? RecordBatch.NO_TIMESTAMP : 1L, null,
                value, CompressionType.SNAPPY, magic == 0 ? TimestampType.NO_TIMESTAMP_TYPE : TimestampType.CREATE_TIME)
                .buffer();
            buf = ByteBuffer.allocate(Records.LOG_OVERHEAD + record.remaining());
            buf.putLong(offset).putInt(record.remaining()).put(record);
            buf.flip();
        }
        addBuffer(partition, buf, 1);
    }

    private static void putStreamHeader(ByteBuffer data) {
        // the start and two versions
        data.put(new byte[] {(byte)0x82, 'S', 'N', 'A', 'P', 'P', 'Y', 0}).putInt(1).putInt(1);
    }

    /** Adds a compressed control batch of a transaction whose only record has a value with the given size, or, if the
        size is -1, a control batch without a record

        @param type the type of the control record: 0 for an aborted transaction, 1 for a committed one
     */
    public synchronized void addControl(int partition, int type, int size) {
        long offset = ends.get(partition);
        if (size < 0) {
            ByteBuffer buf = ByteBuffer.allocate(DefaultRecordBatch.RECORD_BATCH_OVERHEAD);
            DefaultRecordBatch.writeEmptyHeader(buf, RecordBatch.CURRENT_MAGIC_VALUE, 1L, (short)0, 0, offset, offset,
                0, TimestampType.CREATE_TIME, 1L, true, true);
            buf.flip();
            addBuffer(partition, buf, 1);
            return;
        }
        MemoryRecordsBuilder builder = new MemoryRecordsBuilder(ByteBuffer.allocate(1024),
            RecordBatch.CURRENT_MAGIC_VALUE, Compression.of(CompressionType.GZIP).build(), TimestampType.CREATE_TIME,
            offset, RecordBatch.NO_TIMESTAMP, 1L, (short)0, 0, true, false, 0, Integer.MAX_VALUE);
        // the key has the version and the type
        builder.append(1L, new byte[] {0, 0, 0, (byte)type}, new byte[size]);
        ByteBuffer buf = builder.build().buffer();
        // the builder makes only the usual control records, so the batch is marked as a control batch here
        buf.put(ATTRIBUTES + 1, (byte)(buf.get(ATTRIBUTES + 1) | CONTROL_FLAG));
        setChecksum(buf);
        addBuffer(partition, buf, 1);
    }

    /** Sets the checksum of a batch of the message format 2 after a change */
    private static void setChecksum(ByteBuffer buf) {
        CRC32C crc = new CRC32C();
        crc.update(buf.array(), buf.arrayOffset() + ATTRIBUTES, buf.limit() - ATTRIBUTES);
        buf.putInt(CRC, (int)crc.getValue());
    }

    /** The positions of the checksum and of the attributes in a batch of the message format 2, and the flag of the
        attributes for a control batch
     */
    private static final int CRC = 17;
    private static final int ATTRIBUTES = 21;
    private static final int CONTROL_FLAG = 0x20;

    private void addBuffer(int partition, ByteBuffer buf, int records) {
        long offset = ends.get(partition);
        byte[] batch = new byte[buf.remaining()];
        buf.get(batch);
        logs.get(partition).put(offset, batch);
        ends.set(partition, offset + records);
    }

    /** Announces an answer with the given size for each request of the given type, and sends nothing of it
     */
    public void announce(String request, int size) {
        announced.put(ApiKeys.valueOf(request), size);
    }

    /** Returns how many requests of the given type arrived
     */
    public int count(String request) {
        synchronized (log) {
            return Collections.frequency(log, request);
        }
    }

    /** Answers each fetch with an authorization error for the topic
     */
    public void refuseTopic() {
        fetchError = Errors.TOPIC_AUTHORIZATION_FAILED;
    }

    /** Answers no fetch before a member leaves the group, so that a poll of the consumer waits
     */
    public void holdFetches() {
        holdFetches = true;
    }

    /** Waits until a fetch has arrived
     */
    public void awaitFetch() throws InterruptedException {
        if (!fetchArrived.await(60, TimeUnit.SECONDS)) {
            throw new IllegalStateException("no fetch arrived");
        }
    }

    /** Returns the committed offset of the partition, or -1 if there is none
     */
    public synchronized long getCommitted(int partition) {
        return committed.getOrDefault(partition, -1L);
    }

    /** Returns what the clients did, without repetitions, separated by ","
     */
    public String getLog() {
        synchronized (log) {
            return String.join(",", new LinkedHashSet<>(log));
        }
    }

    /** Waits until a client did the given
     */
    public void await(String entry) throws InterruptedException {
        long end = System.nanoTime() + TimeUnit.SECONDS.toNanos(60);
        synchronized (log) {
            while (!log.contains(entry)) {
                long ms = TimeUnit.NANOSECONDS.toMillis(end - System.nanoTime());
                if (ms <= 0) {
                    throw new IllegalStateException("no " + entry + "; the clients did: " + log);
                }
                log.wait(ms);
            }
        }
    }

    private void add(String entry) {
        synchronized (log) {
            log.add(entry);
            log.notifyAll();
        }
    }

    /** Closes the broker and all connections
     */
    public void close() throws IOException {
        memberLeft.countDown();
        server.close();
        synchronized (sockets) {
            for (Socket s : sockets) {
                s.close();
            }
        }
    }

    private static void startThread(Runnable r) {
        Thread t = new Thread(r);
        t.setDaemon(true);
        t.start();
    }

    private void accept() {
        while (true) {
            try {
                Socket s = server.accept();
                synchronized (sockets) {
                    sockets.add(s);
                    if (server.isClosed()) {
                        s.close();
                    }
                }
                startThread(() -> serve(s));
            } catch (IOException e) {
                // closed
                return;
            }
        }
    }

    private void serve(Socket s) {
        try (s) {
            if (s instanceof SSLSocket) {
                SSLSocket ssl = (SSLSocket)s;
                ssl.startHandshake();
                add(ssl.getSession().getProtocol());
                if (ssl.getNeedClientAuth()) {
                    ssl.getSession().getPeerCertificates();
                    add("client certificate");
                }
            }
            // the login of this connection
            SaslServer sasl = null;
            DataInputStream in = new DataInputStream(s.getInputStream());
            DataOutputStream out = new DataOutputStream(s.getOutputStream());
            while (true) {
                byte[] data = new byte[in.readInt()];
                in.readFully(data);
                ByteBuffer buf = ByteBuffer.wrap(data);
                RequestHeader header = RequestHeader.parse(buf);
                AbstractRequest req = AbstractRequest.parseRequest(header.apiKey(), header.apiVersion(),
                    new ByteBufferAccessor(buf)).request;
                Integer size = announced.get(header.apiKey());
                if (size != null) {
                    add(header.apiKey().name());
                    out.writeInt(size);
                    out.flush();
                    // until the client closes the connection
                    in.read();
                    return;
                }
                AbstractResponse ans;
                switch (header.apiKey()) {
                    case SASL_HANDSHAKE: {
                        String mechanism = ((SaslHandshakeRequest)req).data().mechanism();
                        add(mechanism);
                        sasl = getSaslServer(mechanism);
                        ans = new SaslHandshakeResponse(new SaslHandshakeResponseData()
                            .setMechanisms(List.of(mechanism)));
                        break;
                    }
                    case SASL_AUTHENTICATE:
                        ans = authenticate(sasl, ((SaslAuthenticateRequest)req).data().authBytes());
                        break;
                    default:
                        if (login && header.apiKey() != ApiKeys.API_VERSIONS && (sasl == null || !sasl.isComplete())) {
                            add("no login");
                            return;
                        }
                        ans = answer(header, req);
                        break;
                }
                // a client that waits for a request finds what came before it as well
                add(header.apiKey().name());
                ByteBuffer resp = RequestUtils.serialize(header.toResponseHeader().data(),
                    header.toResponseHeader().headerVersion(), ans.data(), header.apiVersion());
                out.writeInt(resp.remaining());
                out.write(resp.array(), resp.arrayOffset() + resp.position(), resp.remaining());
                out.flush();
            }
        } catch (IOException e) {
            // the connection was closed
        } catch (Throwable e) {
            System.out.println("KafkaTestBroker: " + e);
            e.printStackTrace(System.out);
        }
    }

    private AbstractResponse authenticate(SaslServer sasl, byte[] data) {
        SaslAuthenticateResponseData d = new SaslAuthenticateResponseData();
        try {
            byte[] answer = sasl.evaluateResponse(data);
            if (answer != null) {
                d.setAuthBytes(answer);
            }
            if (sasl.isComplete()) {
                add("login: " + sasl.getAuthorizationID());
            }
        } catch (Exception e) {
            add("login refused");
            d.setErrorCode(Errors.SASL_AUTHENTICATION_FAILED.code()).setErrorMessage("login refused");
        }
        return new SaslAuthenticateResponse(d);
    }

    /** Checks the login of a client; Kafka's server for OAUTHBEARER needs a handler of this type
     */
    private static class LoginChecker implements AuthenticateCallbackHandler {
        private final String mechanism;

        LoginChecker(String mechanism) {
            this.mechanism = mechanism;
        }

        @Override
        public void configure(Map<String, ?> configs, String mechanism, List<AppConfigurationEntry> entries) {
        }

        @Override
        public void handle(Callback[] callbacks) throws IOException, UnsupportedCallbackException {
            checkLogin(mechanism, callbacks);
        }

        @Override
        public void close() {
        }
    }

    private static SaslServer getSaslServer(String mechanism) throws Exception {
        LoginChecker checker = new LoginChecker(mechanism);
        switch (mechanism) {
            case "PLAIN":
                return new PlainSaslServer(checker);
            case "OAUTHBEARER":
                return new OAuthBearerSaslServer(checker);
            default:
                return new ScramSaslServer(ScramMechanism.forMechanismName(mechanism), Map.of(), checker);
        }
    }

    /** Checks the login of a client: the user "user" with the password "password", or the token "token"
     */
    private static void checkLogin(String mechanism, Callback[] callbacks) throws IOException,
            UnsupportedCallbackException {
        String user = null;
        for (Callback c : callbacks) {
            if (c instanceof NameCallback) {
                user = ((NameCallback)c).getDefaultName();
            } else if (c instanceof PlainAuthenticateCallback) {
                PlainAuthenticateCallback p = (PlainAuthenticateCallback)c;
                p.authenticated("user".equals(user) && "password".equals(new String(p.password())));
            } else if (c instanceof ScramCredentialCallback) {
                if ("user".equals(user)) {
                    try {
                        ((ScramCredentialCallback)c).scramCredential(new ScramFormatter(
                            ScramMechanism.forMechanismName(mechanism)).generateCredential("password", 4096));
                    } catch (NoSuchAlgorithmException e) {
                        throw new IOException(e);
                    }
                }
            } else if (c instanceof OAuthBearerValidatorCallback) {
                OAuthBearerValidatorCallback v = (OAuthBearerValidatorCallback)c;
                if ("token".equals(v.tokenValue())) {
                    v.token(new KafkaTestLoginHandler.Token());
                } else {
                    v.error("invalid_token", null, null);
                }
            }
        }
    }

    private AbstractResponse answer(RequestHeader header, AbstractRequest req) throws Exception {
        switch (header.apiKey()) {
            case API_VERSIONS:
                return apiVersions();
            case METADATA:
                return metadata(header.apiVersion());
            case FIND_COORDINATOR:
                return new FindCoordinatorResponse(new FindCoordinatorResponseData().setNodeId(0).setHost("127.0.0.1")
                    .setPort(getPort()));
            case JOIN_GROUP:
                return joinGroup(((JoinGroupRequest)req).data(), header.apiVersion());
            case SYNC_GROUP: {
                SyncGroupRequestData d = ((SyncGroupRequest)req).data();
                return new SyncGroupResponse(new SyncGroupResponseData().setProtocolType(d.protocolType())
                    .setProtocolName(d.protocolName()).setAssignment(d.assignments().get(0).assignment()));
            }
            case HEARTBEAT:
                return new HeartbeatResponse(new HeartbeatResponseData());
            case LEAVE_GROUP:
                memberLeft.countDown();
                return new LeaveGroupResponse(new LeaveGroupResponseData());
            case OFFSET_FETCH:
                return offsetFetch(header.apiVersion());
            case OFFSET_COMMIT:
                return offsetCommit(((OffsetCommitRequest)req).data());
            case LIST_OFFSETS:
                return listOffsets(((ListOffsetsRequest)req).data());
            case FETCH:
                return fetch(((FetchRequest)req).data());
            default:
                throw new IllegalStateException("unexpected request: " + header.apiKey());
        }
    }

    private static AbstractResponse apiVersions() {
        ApiVersionsResponseData d = new ApiVersionsResponseData();
        for (ApiKeys k : new ApiKeys[] {ApiKeys.API_VERSIONS, ApiKeys.SASL_HANDSHAKE, ApiKeys.SASL_AUTHENTICATE,
                ApiKeys.METADATA, ApiKeys.FIND_COORDINATOR, ApiKeys.JOIN_GROUP, ApiKeys.SYNC_GROUP, ApiKeys.HEARTBEAT,
                ApiKeys.LEAVE_GROUP, ApiKeys.OFFSET_FETCH, ApiKeys.OFFSET_COMMIT, ApiKeys.LIST_OFFSETS,
                ApiKeys.FETCH}) {
            short max = k.latestVersion();
            // the versions of the simple requests for one group and for topics by name
            if (k == ApiKeys.FETCH) {
                max = 11;
            } else if (k == ApiKeys.OFFSET_FETCH) {
                max = 7;
            } else if (k == ApiKeys.FIND_COORDINATOR) {
                max = 3;
            }
            d.apiKeys().add(new ApiVersionsResponseData.ApiVersion().setApiKey(k.id).setMinVersion(k.oldestVersion())
                .setMaxVersion(max));
        }
        return new ApiVersionsResponse(d);
    }

    private AbstractResponse metadata(short version) {
        MetadataResponseData d = new MetadataResponseData().setClusterId("test").setControllerId(0);
        d.brokers().add(new MetadataResponseData.MetadataResponseBroker().setNodeId(0).setHost("127.0.0.1")
            .setPort(getPort()));
        List<MetadataResponseData.MetadataResponsePartition> partitions = new ArrayList<>();
        for (int i = 0; i < logs.size(); ++i) {
            partitions.add(new MetadataResponseData.MetadataResponsePartition().setPartitionIndex(i).setLeaderId(0)
                .setLeaderEpoch(0).setReplicaNodes(List.of(0)).setIsrNodes(List.of(0)));
        }
        d.topics().add(new MetadataResponseData.MetadataResponseTopic().setName(topic).setTopicId(topicId)
            .setPartitions(partitions));
        return new MetadataResponse(d, version);
    }

    private static AbstractResponse joinGroup(JoinGroupRequestData req, short version) {
        if (req.memberId().isEmpty()) {
            return new JoinGroupResponse(new JoinGroupResponseData().setErrorCode(Errors.MEMBER_ID_REQUIRED.code())
                .setMemberId(MEMBER).setProtocolName("").setLeader(""), version);
        }
        JoinGroupRequestData.JoinGroupRequestProtocol p = req.protocols().iterator().next();
        return new JoinGroupResponse(new JoinGroupResponseData().setGenerationId(1).setProtocolType("consumer")
            .setProtocolName(p.name()).setLeader(MEMBER).setMemberId(MEMBER).setMembers(List.of(
                new JoinGroupResponseData.JoinGroupResponseMember().setMemberId(MEMBER).setMetadata(p.metadata()))),
            version);
    }

    private synchronized AbstractResponse offsetFetch(short version) {
        List<OffsetFetchResponseData.OffsetFetchResponsePartitions> partitions = new ArrayList<>();
        for (int i = 0; i < logs.size(); ++i) {
            partitions.add(new OffsetFetchResponseData.OffsetFetchResponsePartitions().setPartitionIndex(i)
                .setCommittedOffset(getCommitted(i)).setMetadata(""));
        }
        return new OffsetFetchResponse.Builder(new OffsetFetchResponseData.OffsetFetchResponseGroup().setTopics(
            List.of(new OffsetFetchResponseData.OffsetFetchResponseTopics().setName(topic).setPartitions(partitions))))
            .build(version);
    }

    private synchronized AbstractResponse offsetCommit(OffsetCommitRequestData req) {
        Map<TopicPartition, Errors> d = new HashMap<>();
        for (OffsetCommitRequestData.OffsetCommitRequestTopic t : req.topics()) {
            for (OffsetCommitRequestData.OffsetCommitRequestPartition p : t.partitions()) {
                committed.put(p.partitionIndex(), p.committedOffset());
                d.put(new TopicPartition(t.name(), p.partitionIndex()), Errors.NONE);
            }
        }
        return new OffsetCommitResponse(0, d);
    }

    private AbstractResponse listOffsets(ListOffsetsRequestData req) {
        List<ListOffsetsResponseData.ListOffsetsPartitionResponse> partitions = new ArrayList<>();
        for (ListOffsetsRequestData.ListOffsetsPartition p : req.topics().get(0).partitions()) {
            partitions.add(new ListOffsetsResponseData.ListOffsetsPartitionResponse()
                .setPartitionIndex(p.partitionIndex()).setOffset(0).setTimestamp(-1));
        }
        return new ListOffsetsResponse(new ListOffsetsResponseData().setTopics(List.of(
            new ListOffsetsResponseData.ListOffsetsTopicResponse().setName(topic).setPartitions(partitions))));
    }

    private AbstractResponse fetch(FetchRequestData req) throws InterruptedException {
        fetchArrived.countDown();
        if (holdFetches) {
            memberLeft.await();
        }
        List<FetchResponseData.PartitionData> partitions = new ArrayList<>();
        boolean empty = true;
        synchronized (this) {
            for (FetchRequestData.FetchTopic t : req.topics()) {
                for (FetchRequestData.FetchPartition p : t.partitions()) {
                    long end = ends.get(p.partition());
                    byte[] data = new byte[0];
                    if (p.fetchOffset() < end && fetchError == Errors.NONE) {
                        data = logs.get(p.partition()).floorEntry(p.fetchOffset()).getValue();
                    }
                    empty = empty && data.length == 0;
                    partitions.add(new FetchResponseData.PartitionData().setPartitionIndex(p.partition())
                        .setErrorCode(fetchError.code()).setHighWatermark(end).setLastStableOffset(end)
                        .setLogStartOffset(0).setRecords(MemoryRecords.readableRecords(ByteBuffer.wrap(data))));
                }
            }
        }
        if (empty) {
            Thread.sleep(EMPTY_FETCH_MS);
        }
        // the client reads the partitions in the order of the answer
        partitions.sort(Comparator.comparingInt(FetchResponseData.PartitionData::partitionIndex));
        FetchResponseData d = new FetchResponseData().setSessionId(0);
        if (!partitions.isEmpty()) {
            d.responses().add(new FetchResponseData.FetchableTopicResponse().setTopic(topic).setPartitions(partitions));
        }
        return FetchResponse.of(d);
    }
}

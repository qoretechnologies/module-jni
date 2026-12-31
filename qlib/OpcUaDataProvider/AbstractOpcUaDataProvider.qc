# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore OpcUaDataProvider module definition

/** AbstractOpcUaDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

    Permission is hereby granted, free of charge, to any person obtaining a
    copy of this software and associated documentation files (the "Software"),
    to deal in the Software without restriction, including without limitation
    the rights to use, copy, modify, merge, publish, distribute, sublicense,
    and/or sell copies of the Software, and to permit persons to whom the
    Software is furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in
    all copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
    FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
    DEALINGS IN THE SOFTWARE.
*/

#! contains all public definitions in the OpcUaDataProvider module
public namespace OpcUaDataProvider {
#! Abstract base class for OPC UA data provider classes
/** The OPC UA client and the connection options, with the credentials and key store passwords of the provider's
    creator, are \c private:internal members, which a subclass cannot read.

    Objects of this class cannot be serialized (\c SERIALIZATION-ERROR), as they hold the OPC UA client and the
    connection options with the credentials of their creator; the members that hold them are \c transient (qore#7944).

    @note The credentials are protected from code that a restricting sandbox governs.  The reflection module lets
    code that is restricted only by parse options (such as \c PO_NO_FILESYSTEM) read the internals of objects, and a
    sandbox that trusts the code with uncontrolled APIs (\c SandboxManager::setUncontrolledApiPolicy()) does so,
    too, so neither of them is a credential boundary
*/
public class AbstractOpcUaDataProvider inherits DataProvider::AbstractDataProvider {
    public {
        #! The largest timeout in milliseconds of a wait of the transport of a client
        /** The transport takes its timeouts as unsigned 32-bit numbers, but gives the TCP connect timeout to the
            network layer as a signed 32-bit number, which a larger value would make negative
        */
        const MaxTransportTimeout = 0x7fffffff;
    }

    #! Refuses the serialization of the object (qore#7944)
    /** The object holds a connection or client authenticated with the credentials of its creator, or the options
        with them; the members that hold them are \c transient, so they are never serialized, and an object restored
        without them could not work, so serialization is refused; a data provider is created again instead

        @throw SERIALIZATION-ERROR always
    */
    private:internal *hash<auto> serializeMembers(*hash<auto> members) {
        throw "SERIALIZATION-ERROR", sprintf("a data provider of the %s module (class %y) cannot be serialized, as it "
            "holds a connection or client authenticated with the credentials of its creator; create a new data "
            "provider instead", "opcua", self.className());
    }

    private:internal {
        #! The OPC UA client
        /** It and the constructor options hold the host's credentials and key store passwords, so subclasses, which
            restricted code can declare, use them only through the token-gated methods of this class (qore#7866)
        */
        transient OpcUaClient client;

        #! Serializes the changes of the client, so that it can be compared and released at once (qore#9331)
        transient Qore::Thread::Mutex client_lock();

        #! Constructor options for the client
        transient hash<auto> copts;
    }

    private {
        #! The endpoint URL
        string url;
    }

    #! Returns the OPC UA client for the classes of this module (qore#7866)
    /** The token is a class of the module that code outside it cannot name or create, so only the module's own
        classes can call it; a subclass that other code declares cannot
    */
    final private *OpcUaClient getOpcUaClientIntern(Priv::ModuleToken token) {
        # the token is checked by identity: other code can declare a class that the type check accepts (qore#7944)
        Priv::check_token(token);
        return client;
    }

    #! Sets the OPC UA client for the classes of this module (qore#7866)
    /** @see getOpcUaClientIntern()
    */
    final private setOpcUaClientIntern(OpcUaClient c, Priv::ModuleToken token) {
        # the token is checked by identity: other code can declare a class that the type check accepts (qore#7944)
        Priv::check_token(token);
        client_lock.lock();
        on_exit client_lock.unlock();
        client = c;
    }

    #! Releases the OPC UA client for the classes of this module (qore#7866)
    /** @see getOpcUaClientIntern()
    */
    final private clearOpcUaClientIntern(Priv::ModuleToken token) {
        # the token is checked by identity: other code can declare a class that the type check accepts (qore#7944)
        Priv::check_token(token);
        *OpcUaClient c;
        {
            client_lock.lock();
            on_exit client_lock.unlock();
            c = remove client;
        }
        delete c;
    }

    #! Releases the OPC UA client for the classes of this module only while it is the given client (qore#9331)
    /** The comparison and the release are made at once, so that a client that another thread set in the meantime is
        kept

        @param c the client to release
        @param token the module's token

        @return @ref True "True" if the client was released, @ref False "False" if the client is another one

        @see getOpcUaClientIntern()
    */
    final private bool clearOpcUaClientIfIntern(OpcUaClient c, Priv::ModuleToken token) {
        # the token is checked by identity: other code can declare a class that the type check accepts (qore#7944)
        Priv::check_token(token);
        *OpcUaClient old;
        {
            client_lock.lock();
            on_exit client_lock.unlock();
            if (client != c) {
                return False;
            }
            old = remove client;
        }
        delete old;
        return True;
    }

    #! Returns the constructor options of the client for the classes of this module (qore#7866)
    /** @see getOpcUaClientIntern()
    */
    final private hash<auto> getOpcUaOptionsIntern(Priv::ModuleToken token) {
        # the token is checked by identity: other code can declare a class that the type check accepts (qore#7944)
        Priv::check_token(token);
        return copts;
    }

    #! Sets the constructor options of the client for the classes of this module (qore#7866)
    /** @see getOpcUaClientIntern()
    */
    final private setOpcUaOptionsIntern(hash<auto> opts, Priv::ModuleToken token) {
        # the token is checked by identity: other code can declare a class that the type check accepts (qore#7944)
        Priv::check_token(token);
        copts = opts;
    }

    #! Creates the object without any arguments for child classes
    private constructor() {
        # Java I/O that the sandbox does not control: sandboxed code is refused (qore#5632)
        DataProviderActionCatalog::checkSandboxAccess(OpcUaDataProvider::AppName);
    }

    #! Creates the object from another object of the same class for child classes
    private constructor(AbstractOpcUaDataProvider prev) {
        # Java I/O that the sandbox does not control: sandboxed code is refused (qore#5632)
        DataProviderActionCatalog::checkSandboxAccess(OpcUaDataProvider::AppName);
        # the child does not take the parent's client: it makes its own when it connects, as the parent does; a child
        # that shared the parent's client disconnected and deleted it when it was destroyed (qore#7978)
        url = prev.url;
        copts = prev.copts;
        # the child inherits the parent's logger as it is: assigned directly, as setLogger() refuses code that acts for
        # sandboxed code to change the logger of an object that its sandbox did not create, and a child that host code
        # creates in a call that sandboxed code makes on a lent provider is the host's (qore#7978)
        logger = prev.logger;
    }

    private:internal {
        #! The unique hash of the object that made the client, and disconnects it
        /** Copied with the other members, and set for a deserialized object: a copy, also one whose copy() was refused
            or ended by a limit before it started, is not this object, and its destructor leaves what the original holds
        */
        transient string owner = self.uniqueHash();
    }

    destructor() {
        if (owner != self.uniqueHash()) {
            return;
        }
        if (client) {
            try {
                # bound the disconnect so a dead server cannot hang object teardown (e.g. monitor
                # thread stop or connection replacement); errors are ignored below
                Priv::JavaObjectCloser::close(client, getConnectTimeout(copts.connect_timeout));
                debug("OPC UA: Disconnected from %y", Priv::ConnectionUrlMasker::maskUrl(url));
            } catch (hash<ExceptionInfo> ex) {
                # ignore disconnect errors in destructor
            }
        }
        delete client;
    }

    #! A copy makes its own client when it connects, as the original does
    /** Before, the copy took the original's client, and the copy's destructor disconnected and deleted it
        (qore#7978)
    */
    copy() {
        remove client;
        # last: from here on, the destructor releases what the copy holds itself
        owner = self.uniqueHash();
    }

    #! Awaits a CompletableFuture with an overall deadline and cooperative cancellation
    /** Polls the future in 500ms increments (so the wait remains interruptible by the Qore
        runtime) up to an overall deadline of \a timeout_ms milliseconds. If the deadline
        expires before the future completes, the future is cancelled and an exception is
        thrown; this guarantees that blocking client operations (for example, connecting to an
        unreachable or firewalled server that silently drops packets) cannot hang indefinitely.

        @param future the CompletableFuture to await
        @param timeout_ms the overall deadline in milliseconds
        @param operation a description of the operation for error messages

        @return the result of the future

        @throw OPCUA-TIMEOUT-ERROR the overall deadline expired before the future completed
        @throw PROGRAM-INTERRUPTED the thread was cancelled during the wait
    */
    static auto awaitFutureWithDeadline(auto future, int timeout_ms, string operation = "OPC UA operation") {
        date deadline = now_us() + milliseconds(timeout_ms);
        while (True) {
            try {
                # waits at most until the deadline
                return future.get(max(1, min(500, ((deadline - now_us()).durationMicroseconds() + 999) / 1000)),
                    TimeUnit::MILLISECONDS);
            } catch (hash<ExceptionInfo> ex) {
                # a TimeoutException of the wait itself means the future has not completed yet; loop, check for
                # cancellation, and enforce the overall deadline; a future that failed with an error that has a
                # timeout in its causes gives an ExecutionException, which is the error of the operation (qore#9331)
                if (ex.desc =~ /^java\.util\.concurrent\.TimeoutException(:|$)/) {
                    # sleep(0) is a cancellation point in Qore; it throws PROGRAM-INTERRUPTED or
                    # THREAD-CANCELLED if cancellation is active
                    sleep(0);
                    if (now_us() >= deadline) {
                        try {
                            future.cancel(True);
                        } catch (hash<ExceptionInfo> ignored) {
                            # ignore any error cancelling the abandoned future
                        }
                        throw "OPCUA-TIMEOUT-ERROR", sprintf("%s timed out after %d ms", operation,
                            timeout_ms);
                    }
                    continue;
                }
                rethrow;
            }
        }
    }

    #! Returns the timeout in milliseconds of each wait of the transport of a client for the given connect timeout
    /** The transport of a client waits for the server's acknowledgement of its Hello message twice before it fails, so
        each wait is half of the connect timeout, at least 1 ms and at most @ref MaxTransportTimeout

        @param connect_timeout the connect timeout in milliseconds; if not given or not positive, the default of
        10000 ms is used, which gives the client's own default of 5000 ms

        @return the timeout in milliseconds of each wait of the transport of a client

        @since OpcUaDataProvider 1.10.0
    */
    static int getTransportTimeout(*int connect_timeout) {
        return min(MaxTransportTimeout, max(1, AbstractOpcUaDataProvider::getConnectTimeout(connect_timeout) / 2));
    }

    #! Returns the connect timeout in milliseconds for the given value of the \c connect_timeout option
    /** @param connect_timeout the value of the \c connect_timeout option

        @return \a connect_timeout if it is positive, otherwise the default of 10000 ms; before, a value that is not
        positive made each connect fail at once with \c OPCUA-TIMEOUT-ERROR, and the discovery of the endpoints of a
        data provider took the default (qore#9331)

        @since OpcUaDataProvider 1.10.0
    */
    static int getConnectTimeout(*int connect_timeout) {
        return connect_timeout > 0 ? connect_timeout : 10000;
    }

    #! Returns the time in milliseconds until the given deadline, at least 1 ms
    /** @param deadline the deadline

        @return the time in milliseconds until the deadline, at least 1 ms, so that a wait whose deadline has passed
        checks the result once and then fails

        @since OpcUaDataProvider 1.10.0
    */
    static int getRemainingTimeout(date deadline) {
        return max(1, ((deadline - now_us()).durationMicroseconds() + 999) / 1000);
    }

    #! Returns the certificates and the login of a client for the given options
    /** The certificate of the server is verified by the rule of the TLS clients: \c ssl_verify_cert applies if it is
        given, a given trust store means that the certificate is verified, and otherwise the process-wide TLS
        verification mode applies.

        @param copts the options of the client

        @return a hash with the following keys:
        - \c key_entry: the certificate and the private key of the client, if it has any
        - \c login: the identity provider
        - \c validator: the validator for the certificate that the connection is encrypted for

        @throw OPCUA-CONFIG-ERROR an option is missing for the security policy or the authentication type, or options
        contradict each other
    */
    private static hash<auto> getSecurity(hash<auto> copts) {
        *string policy = copts.security_policy;
        *string mode = copts.message_security_mode;
        bool none = policy == "None";
        if (none ? (mode && mode != "None") : (mode == "None")) {
            throw "OPCUA-CONFIG-ERROR", sprintf("option `message_security_mode` %y cannot be used %s; the value `None` "
                "of the options `security_policy` and `message_security_mode` can only be used together", mode,
                policy ? sprintf("with `security_policy` %y", policy) : "without `security_policy`");
        }

        *string keystore = copts."ssl.keystore.location";
        *string truststore = copts."ssl.truststore.location";
        if (!none && !keystore) {
            throw "OPCUA-CONFIG-ERROR", sprintf("%s requires `ssl.keystore.location` to be set to a keystore with the "
                "certificate and the private key of the client; a connection without any protection is made only if "
                "`security_policy` is set to `None`",
                policy ? sprintf("`security_policy` %y", policy) : "a protected connection");
        }
        # code that asks for the verification, with the option or with a trust store
        bool verify_given = copts.ssl_verify_cert ?? truststore.val();
        bool verify = verify_given || (!exists copts.ssl_verify_cert
            && get_global_tls_verify_mode() == TlsVerifyMode::Strict);
        if (!truststore && (none ? verify_given : verify)) {
            throw "OPCUA-CONFIG-ERROR", "the verification of the server's certificate requires "
                "`ssl.truststore.location` to be set to a truststore with the certificate of the root CA of the "
                "server's certificate, or with the server's certificate if it is self-signed; "
                "it is turned off only if `ssl_verify_cert` is `False`";
        }

        hash<auto!> rv = {
            "validator": verify && truststore
                ? OpcUaSecurity::checkServer(AbstractOpcUaDataProvider::loadStore(copts, "truststore"), copts.url)
                : OpcUaSecurity::acceptAll(),
        };
        string auth_type = copts.auth_type ?? "Anonymous";
        if (keystore && (!none || auth_type == "Certificate")) {
            rv.key_entry = OpcUaSecurity::getKeyEntry(AbstractOpcUaDataProvider::loadStore(copts, "keystore"),
                copts."ssl.keystore.password" ?? "");
        }
        switch (auth_type) {
            case "UsernamePassword":
                if (!copts.username.val()) {
                    throw "OPCUA-CONFIG-ERROR", "`UsernamePassword` authentication requires `username` to be set";
                }
                rv.login = OpcUaSecurity::usernameLogin(copts.username ?? "", copts.password ?? "", rv.validator,
                    !none || verify_given);
                break;
            case "Certificate":
                if (!rv.key_entry) {
                    throw "OPCUA-CONFIG-ERROR", "Certificate authentication requires `ssl.keystore.location` to be set";
                }
                rv.login = OpcUaSecurity::certificateLogin(rv.key_entry);
                break;
            case "Anonymous":
                rv.login = new AnonymousProvider();
                break;
            default:
                throw "OPCUA-CONFIG-ERROR", sprintf("unknown `auth_type` %y; expecting `Anonymous`, "
                    "`UsernamePassword` or `Certificate`", auth_type);
        }
        return rv;
    }

    #! Returns the key store or the trust store in the options
    private static KeyStore loadStore(hash<auto> copts, string name) {
        string prefix = "ssl." + name;
        # the file is read with Qore I/O, which respects the sandbox's file system restrictions
        return OpcUaSecurity::loadStore(ReadOnlyFile::readBinaryFile(copts{prefix + ".location"}),
            copts{prefix + ".password"} ?? "", copts{prefix + ".type"} ?? "PKCS12");
    }

    #! The options that name local files that the module reads
    const FileOptions = ("ssl.keystore.location", "ssl.truststore.location");

    #! Refuses options that name local files to calling code that is restricted from the file system
    /** The module's code reads the key store and trust store files with its own %Program's options, so the
        restrictions of the calling code are checked here, also those of the code that a lent object was lent to
        (@ref Qore::SandboxManager::isLentToRestricted() "SandboxManager::isLentToRestricted()"); the data providers
        and clients of a connection take the options of its creator without the check

        @throw PERMISSION-DENIED the calling code is restricted from the \c FILESYSTEM functional domain, and the
        options name a key store or trust store file
    */
    static checkFileOptions(*hash<auto> copts) {
        *list<string> names = map $1, FileOptions, exists copts{$1};
        if (names && SandboxManager::isLentToRestricted(DOM_FILESYSTEM)) {
            throw "PERMISSION-DENIED", sprintf("the calling code may not use the opcua option(s) %y, which name local "
                "files, as it is restricted from the FILESYSTEM functional domain", names);
        }
    }

    #! Returns a configured OPC UA client for the given options
    /** The client discovers the endpoints of the server before it is created; the discovery is bounded by the given
        deadline, or else by the connect timeout of the options

        @param copts the options of the client
        @param logger an optional logger for debug messages
        @param deadline the time by which the discovery of the server's endpoints must complete; if not given, the
        connect timeout of the options (or 10 seconds) from now

        @return the client, which is not connected

        @throw APP-SANDBOX-ACCESS-DENIED the calling code is sandboxed
        @throw PERMISSION-DENIED the calling code is restricted from the \c FILESYSTEM functional domain, and the
        options name a key store or trust store file
        @throw OPCUA-CONFIG-ERROR an option is missing for the security policy or the authentication type, or options
        contradict each other
        @throw OPCUA-TIMEOUT-ERROR the discovery of the server's endpoints did not complete by the deadline
    */
    static OpcUaClient getClient(hash<auto> copts, *LoggerInterface logger, *date deadline) {
        # Java I/O that the sandbox does not control: sandboxed code is refused
        DataProviderActionCatalog::checkSandboxAccess(OpcUaDataProvider::AppName);
        # the options of the calling code
        AbstractOpcUaDataProvider::checkFileOptions(copts);
        return AbstractOpcUaDataProvider::getClientIntern(copts, logger, deadline);
    }

    #! Returns a client for the module's connections and data providers, which check their callers themselves
    /** A data provider that the host lent to sandboxed code connects its client with the options of its creator
    */
    static OpcUaClient getClient(hash<auto> copts, *LoggerInterface logger, *date deadline, Priv::ModuleToken token) {
        Priv::check_token(token);
        return AbstractOpcUaDataProvider::getClientIntern(copts, logger, deadline);
    }

    static private:internal OpcUaClient getClientIntern(hash<auto> copts, *LoggerInterface logger, *date deadline) {
        if (!exists deadline) {
            deadline = now_us() + milliseconds(AbstractOpcUaDataProvider::getConnectTimeout(copts.connect_timeout));
        }
        @debug {
            if (logger) {
                # the credentials of the URL are masked (qore#9331)
                logger.debug("AbstractOpcUaDataProvider::getClient() url: %y",
                    exists copts.url ? Priv::ConnectionUrlMasker::maskUrl(copts.url) : NOTHING);
            }
        }

        # an endpoint with another security than the one asked for is never selected (an error names what the server
        # offers)
        hash<auto> security = AbstractOpcUaDataProvider::getSecurity(copts);
        auto endpoint_selector = OpcUaEndpointSelector::forSecurity(copts.security_policy,
            copts.message_security_mode);
        # the mode of the process asks for the check, but the policy None works without it
        if (logger && copts.security_policy == "None" && copts.auth_type == "UsernamePassword"
            && !copts."ssl.truststore.location" && !exists copts.ssl_verify_cert
            && get_global_tls_verify_mode() == TlsVerifyMode::Strict) {
            logger.warn("OPC UA client for %y: the login is sent with `security_policy` `None` to a server whose "
                "certificate is not verified, so its password is not protected; set `ssl.truststore.location` to "
                "verify the certificate, or `ssl_verify_cert` to `False` to accept every one",
                exists copts.url ? Priv::ConnectionUrlMasker::maskUrl(copts.url) : NOTHING);
        }

        # create config builder consumer (Milo 1.1.x: a Consumer<OpcUaClientConfigBuilder> that mutates
        # the builder in place; it no longer returns a built config)
        auto config_builder = implement_interface(
            new QoreInvocationHandler(auto sub (Method method, *list<auto> args) {
                if (method.getName() != "accept") {
                    return;
                }
                auto cfg = args[0];
                cfg.setApplicationName(
                    LocalizedText::english(copts.application_name ?? "QoreOpcUaClient"));
                cfg.setApplicationUri(copts.application_uri ?? "urn:qore:opcua:client");
                cfg.setRequestTimeout(UInteger::valueOf(copts.request_timeout ?? 10000));
                cfg.setSessionTimeout(UInteger::valueOf(copts.session_timeout ?? 120000));

                cfg.setIdentityProvider(security.login);
                # checks the certificate that the connection is encrypted for
                cfg.setCertificateValidator(security.validator);
                if (security.key_entry) {
                    OpcUaSecurity::setClientCertificate(cfg, security.key_entry, !copts.application_uri);
                }
            }),
            load_class("java/util/function/Consumer")
        );

        # transport config consumer (Milo 1.1.x): the connect timeout bounds the transport's TCP connect and its wait
        # for the server's acknowledgement of its Hello message; each wait is half of the connect timeout (the default
        # of 10 seconds gives the client's own default of 5 seconds), so that the transport's own error comes before
        # the deadline of the discovery and of the connect
        int transport_timeout = AbstractOpcUaDataProvider::getTransportTimeout(copts.connect_timeout);
        auto transport_config = implement_interface(
            new QoreInvocationHandler(auto sub (Method method, *list<auto> args) {
                if (method.getName() != "accept") {
                    return;
                }
                args[0].setConnectTimeout(UInteger::valueOf(transport_timeout));
                args[0].setAcknowledgeTimeout(UInteger::valueOf(transport_timeout));
            }),
            load_class("java/util/function/Consumer")
        );

        # the discovery of the server's endpoints, as OpcUaClient::create() makes it, but bounded by the deadline:
        # OpcUaClient::create() waits for the endpoints without any bound, so that a server that acknowledges the
        # client's Hello message and then never answers held the caller for two minutes; when the deadline expires,
        # the discovery's connection is closed; the errors give the URL with its credentials, so they are masked
        # (qore#9331)
        string url = copts.url;
        OpcUaClient opcua_client = Priv::ConnectionUrlMasker::call(OpcUaClient sub () {
            OpcUaDiscovery discovery(url, transport_config);
            on_exit discovery.close();
            AbstractOpcUaDataProvider::awaitFutureWithDeadline(discovery.discover(),
                AbstractOpcUaDataProvider::getRemainingTimeout(deadline),
                sprintf("OPC UA discovery of the endpoints of %y", Priv::ConnectionUrlMasker::maskUrl(url)));
            return discovery.createClient(endpoint_selector, config_builder);
        }, url);

        return opcua_client;
    }
}
}

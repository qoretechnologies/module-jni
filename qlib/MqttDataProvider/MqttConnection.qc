# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore MqttDataProvider module definition

/** MqttConnection.qc Copyright 2022 - 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the MqttDataProvider module
public namespace MqttDataProvider {
#! class for MQTT connections
/** supports the options from @ref MqttDataProvider::ConstructorOptions
*/
public class MqttConnection inherits ConnectionProvider::AbstractConnectionWithInfo {
    #! Returns the functional domains of the connection's clients (qoretechnologies/qore#7096)
    /** The clients connect to an MQTT broker, also those of BusyLightConnection
    */
    private final int getConnectionDomainsImpl() {
        # the clients also read the keystore and truststore files of the options (qore#7811)
        return DOM_NETWORK | DOM_FILESYSTEM;
    }

    public {
        #! Connection entry info
        const ConnectionScheme = ConnectionProvider::connection_scheme_presentation("MqttDataProvider",
            "MqttConnection", "en", <ConnectionSchemeInfo>{
            "display_name": "MQTT Connection",
            "short_desc": "A connection to an MQTT server",
            "desc": "A connection to an MQTT server",
            "cls": Class::forName("MqttConnection"),
            "options": cast<hash<string, hash<ConnectionOptionInfo>>>(
                map {
                    $1.key: cast<hash<ConnectionOptionInfo>>($1.value - ("type", "required") + {
                        "type": MqttConnection::getType($1.value),
                        "freeform": MqttConnection::isFreeform($1.value),
                    })
                }, MqttDataProvider::ConstructorOptions.pairIterator(),
                $1.key !~ /^subscription_/ && $1.key !~ /^will_/ && $1.key != "url"
                && $1.key != "no_local" && $1.key != "retain_as_published" && $1.key != "retain_handling"
            ) + {
                "disable_automatic_pings": <ConnectionOptionInfo>{
                    "display_name": "Disable automatic pings?",
                    "short_desc": "Disables automatic pings",
                    "type": "bool",
                    "desc": "Disables automatic pings; useful for rate-limited or metered connections",
                },
            },
            "schemes": {
                "mqtt": True,
                "mqtttcp": True,
                "mqttssl": True,
            },
            "base_scheme_map": {
                "ssl": "mqttssl",
                "tcp": "mqtttcp",
            },
        });
    }

    #! Creates the object from the arguments
    constructor(string name, string desc, string url, hash<auto> attr = {}, hash<auto> options = {},
            *LoggerInterface logger) : AbstractConnectionWithInfo(name, desc, url, attr, options, logger) {
        # Java I/O that the sandbox does not control: sandboxed code is refused (qore#5632)
        DataProviderActionCatalog::checkSandboxAccess(MqttDataProvider::AppName);
        setRealUrl(url);
    }

    #! Creates the object from the arguments
    /** @param config with the following keys:
        - name (required string): the connection name
        - display_name (optional string): the display name
        - short_desc (optional string): a short description in plain text
        - desc (optional string): a long description with markdown formatting
        - url (required string): the connection URL
        - opts (optional hash): connection options
        - logger (optional LoggerInterface object): logger for the connection
        @param attr optional connection attributes
        - monitor (optional bool): should the connection be monitored? Default: True
        - enabled (optional bool): is the connection enabled? Default: True
        - locked (optional bool): is the connection locked? Default: False
        - debug_data (optional bool): debug data? Default: False
        - tags (optional hash): tags for the connection; no default value

        @throw CONNECTION-OPTION-ERROR missing or invalid connection option or attribute
    */
    constructor(hash<auto> config, *hash<auto> attr) : AbstractConnectionWithInfo(config, attr) {
        # Java I/O that the sandbox does not control: sandboxed code is refused (qore#5632)
        DataProviderActionCatalog::checkSandboxAccess(MqttDataProvider::AppName);
    }

    #! returns the string type name for the connection object
    string getType() {
        return "mqttssl";
    }

    #! Returns @ref True, as this connection class returns a data provider with the @ref getDataProvider() method
    /** @return @ref True, as this connection class returns a data provider with the @ref getDataProvider() method

        @see @ref getDataProvider()
    */
    bool hasDataProvider() {
        return True;
    }

    #! Returns the data provider application name this connection serves
    /** @return the data provider application name this connection serves
    */
    *string getAppName() {
        return "MQTT";
    }

    #! Returns a @ref MqttDataProvider object for this connection
    /** @param constructor_options any additional constructor options for the data provider

        @return a data provider object for this connection, if supported
    */
    AbstractDataProvider getDataProvider(*hash<auto> constructor_options) {
        # the data provider is created from the members that the connection's creator set and only with options that
        # cannot change its target, for code that the host lent the connection to and that is restricted from a
        # domain of its clients (ConnectionProvider's getLentDataProviderSource(); qore#7811)
        return new MqttDataProvider(self, constructor_options);
    }

    #! Returns the object that a data provider of the connection is created from for the calling code (qore#7811)
    /** The connection itself, or, for code that the host lent the connection to and that is restricted from a
        domain of its clients, a private copy with the members that its creator set; such code may give the data
        provider only the options that cannot change its target (see
        \c ConnectionProvider::AbstractConnection::getLentDataProviderSource())

        @param constructor_options the constructor options of the data provider

        @return the object to take the options of the data provider from
    */
    final MqttConnection getDataProviderSource(*hash<auto> constructor_options) {
        return cast<MqttConnection>(getLentDataProviderSource(constructor_options));
    }

    #! Returns the confined source connection for a data provider, and proves the connection is genuine (qore#7944)
    /** The data providers call this static method instead of getDataProviderSource() on a connection object given to
        them: that method is public and overridable, so an object of a class that other code declares with the name
        and signature of this class (which the type check of the parameter accepts) would run its own.
        getLentDataProviderSource() is a \c final \c private method of the base connection class, which cannot be
        called on such a look-alike object from this class, so this method is refused for one; for a genuine
        connection it confines the members and options for a restricted borrower exactly as getDataProviderSource()
        does.
    */
    static MqttConnection getConfiguredSource(MqttConnection conn, *hash<auto> constructor_options) {
        return cast<MqttConnection>(conn.getLentDataProviderSource(constructor_options));
    }

    #! Returns the string type for the first data provider type
    static string getType(hash<DataProviderOptionInfo> opt) {
        *hash<auto> tags = opt.type[0].getTags();
        if (tags && tags{DTT_FromFile}) {
            return "file-as-string";
        }
        string type = opt.type[0].getName();
        if (type[0] == "*") {
            splice type, 0, 1;
        }
        return type;
    }

    #! Returns True if the first data provider type supports freeform file locations
    static bool isFreeform(hash<DataProviderOptionInfo> opt) {
        *hash<auto> tags = opt.type[0].getTags();
        return tags ? (tags{DTT_FromLocation} ?? False) : False;
    }

    #! Returns the hash of the connection's URL, made from the URL with its credentials masked (qore#9331)
    /** The URL is checked as by the base class; the hash, which is given as the \c url_hash of the connection's
        information, has no credential, also in a path parameter or a query parameter of the URL (see
        \c Priv::ConnectionUrlMasker::parseUrl())
    */
    private hash<auto> parseUrl(string url) {
        AbstractConnectionWithInfo::parseUrl(url);
        return Priv::ConnectionUrlMasker::parseUrl(url);
    }

    #! Returns the URL of the connection with its credentials masked (qore#9331)
    /** The safe URL, which the connection gives in its information, its ping results and getSafeUrl(), has the
        password of any user information and the values of the URL parameters with a sensitive name masked (see
        \c Priv::ConnectionUrlMasker)
    */
    private string getSafeUrl(hash<auto> urlh) {
        return Priv::ConnectionUrlMasker::maskUrl(url);
    }

    #! Returns the ConnectionSchemeInfo hash for this object
    private hash<ConnectionSchemeInfo> getConnectionSchemeInfoImpl() {
        return ConnectionScheme;
    }

    #! Returns a hash of data provider constructor option info, if applicable
    /** @return a hash of data provider constructor option info for the primary data provider, if applicable
    */
    private *hash<string, hash<DataProviderOptionInfo>> getDataProviderConstructorOptionsImpl() {
        return MqttDataProvider::ConstructorOptions;
    }

    #! Override to set child data provider capabilities once per child class
    private setChildCapabilities() {
        children_can_support_observers = True;
        children_can_support_messages = True;
    }

    #! Returns options for a debug message, with the values of sensitive options and the credentials of URLs masked
    /** @param opts the options
        @param option_info the descriptions of the options, whose \c sensitive flags mark sensitive options

        @return a copy of \a opts for a debug message, with its credentials masked (qore#9331); the URL and the
        server URIs are masked as server URIs, also when they have no scheme
    */
    private static *hash<auto> getMaskedDebugOptions(*hash<auto> opts, *hash<auto> option_info) {
        *hash<auto> rv = Priv::ConnectionUrlMasker::maskOptions(opts, option_info);
        foreach string key in (("url", "server_uris")) {
            # an option marked sensitive stays masked as a whole
            if (option_info{key}.sensitive) {
                continue;
            }
            if (opts{key}.typeCode() == NT_STRING) {
                rv{key} = Priv::ConnectionUrlMasker::maskServerUri(opts{key}, MqttClientSchemes);
            } else if (opts{key}.typeCode() == NT_LIST && rv{key}.typeCode() == NT_LIST) {
                rv{key} = map $1.typeCode() == NT_STRING
                    ? Priv::ConnectionUrlMasker::maskServerUri($1, MqttClientSchemes)
                    : rv{key}[$#], opts{key};
            }
        }
        return rv;
    }

    #! Returns the options of the connection without the values of its sensitive options, and with the credentials of
    #! its URL and server URIs masked
    /** Used for the information (getInfo() without the \c with_passwords option), the extended information and the
        ping results of the connection: the base implementation removes the options that are declared sensitive and
        gives the other options as its version of ConnectionProvider does; the \c url and \c server_uris options are
        server URIs, whose credentials are masked from their original values as in debug messages (see
        getMaskedDebugOptions()), also when they have no scheme, so that they are given in the same form with every
        version of ConnectionProvider (qore#9331)

        @param opts the options of the connection

        @return the options to show
    */
    private *hash<auto> getSafeOptions(*hash<auto> opts) {
        *hash<auto> rv = AbstractConnectionWithInfo::getSafeOptions(opts);
        # the server URIs are masked from the original values, as the base implementation can give them masked in a
        # form of its own; only those that the base kept, so an option declared sensitive stays removed
        *hash<auto> uris = opts{(map $1, ("url", "server_uris"), rv.hasKey($1))};
        return uris ? rv + MqttConnection::getMaskedDebugOptions(uris) : rv;
    }

    #! this method must return the connection object corresponding to the object's configuration
    /** @param connect if @ref True "True" then the connection should be returned connected (and if possible a
        round-trip "ping" of the server should be made)
        @param rtopts options to override connection options

        @return the connection object
    */
    private MqttConnectionWrapper getImpl(bool connect = True, *hash<auto> rtopts) {
        @debug {
            # the values of sensitive options and the credentials of URLs are masked (qore#9331)
            LoggerWrapper::debug("MqttConnection::getImpl() connect: %y rtopts: %y", connect,
                MqttConnection::getMaskedDebugOptions(rtopts, ConnectionScheme.options));
        }
        # ConnectionProvider confines the members and runtime options for code that the host lent the connection to
        # the members of the creator and only runtime options that cannot change the target for code that the host
        # lent the connection to, also when a subclass calls this method directly (qore#7811)
        MqttConnection src = cast<MqttConnection>(getLentTargetSource(rtopts));
        hash<auto> opts = src.orig_opts + {"url": src.real_url} + rtopts;
        hash<auto> copts = MqttDataProvider::getClient(opts, logger, Priv::Token);
        if (connect) {
            # the errors of the connection can give the URL and the server URIs with their credentials (qore#9331)
            Priv::ConnectionUrlMasker::callServer(sub () {
                copts.client.connect(copts.opts);
            }, (opts.url,) + opts.server_uris, MqttClientSchemes);
        }
        return new MqttConnectionWrapper(copts.client, copts.opts);
    }

    #! Called by the constructor to set the real URL
    /** @param url the new URL

        sets the real HTTP URL for HTTP-based connections
    */
    private setRealUrl(*string url) {
        if (exists url) {
            real_url = url;
            if (url =~ /^mqtt:/) {
                real_url =~ s/^mqtt:/tcp:/;
            } else {
                real_url =~ s/^mqtt//;
            }
        }
    }
}
}

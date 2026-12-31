# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore OpcUaDataProvider module definition

/** OpcUaConnection.qc Copyright 2026 Qore Technologies, s.r.o.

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
#! class for OPC UA connections
/** supports the options from @ref OpcUaDataProvider::ConstructorOptions
*/
public class OpcUaConnection inherits ConnectionProvider::AbstractConnectionWithInfo {
    #! Returns the functional domains of the connection's clients (qoretechnologies/qore#7096)
    /** The clients connect to an OPC UA server
    */
    private final int getConnectionDomainsImpl() {
        # the module also reads the key store and trust store files of the options
        return DOM_NETWORK | DOM_FILESYSTEM;
    }

    #! Returns @ref True: the options of the connection and of its data providers name local files
    /** The module's code reads them, so code restricted from the \c FILESYSTEM domain that the host lent the
        connection to uses it only with the members and options that its creator gave (qore#7811)
    */
    private bool canUseFilePathsImpl() {
        return True;
    }

    public {
        #! Connection entry info
        const ConnectionScheme = ConnectionProvider::connection_scheme_presentation("OpcUaDataProvider",
            "OpcUaConnection", "en", <ConnectionSchemeInfo>{
            "display_name": "OPC UA Connection",
            "short_desc": "A connection to an OPC UA server",
            "desc": "A connection to an OPC UA server",
            "cls": Class::forName("OpcUaConnection"),
            "options": cast<hash<string, hash<ConnectionOptionInfo>>>(
                map {
                    $1.key: cast<hash<ConnectionOptionInfo>>($1.value - ("type", "required") + {
                        "type": OpcUaConnection::getType($1.value),
                    })
                }, OpcUaDataProvider::ConstructorOptions.pairIterator(),
                $1.key !~ /^monitored_/ && $1.key != "publishing_interval"
                && $1.key != "sampling_interval" && $1.key != "queue_size"
                && $1.key != "discard_oldest" && $1.key != "url"
            ),
            "schemes": {
                "opcua": True,
                "opcuatcp": True,
            },
            "base_scheme_map": {
                "opc.tcp": "opcuatcp",
            },
        });
    }

    #! Creates the object from the arguments
    constructor(string name, string desc, string url, hash<auto> attr = {}, hash<auto> options = {},
            *LoggerInterface logger) : AbstractConnectionWithInfo(name, desc, url, attr, options, logger) {
        # Java I/O that the sandbox does not control: sandboxed code is refused (qore#5632)
        DataProviderActionCatalog::checkSandboxAccess(OpcUaDataProvider::AppName);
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
        DataProviderActionCatalog::checkSandboxAccess(OpcUaDataProvider::AppName);
    }

    #! returns the string type name for the connection object
    string getType() {
        return "opcuatcp";
    }

    #! Returns @ref True, as this connection class returns a data provider with the @ref getDataProvider() method
    bool hasDataProvider() {
        return True;
    }

    #! Returns the data provider application name this connection serves
    *string getAppName() {
        return "OpcUA";
    }

    #! Returns an @ref OpcUaDataProvider object for this connection
    AbstractDataProvider getDataProvider(*hash<auto> constructor_options) {
        # the data provider is created from the members that the connection's creator set and only with options that
        # cannot change its target, for code that the host lent the connection to and that is restricted from a
        # domain of its clients (ConnectionProvider's getLentDataProviderSource(); qore#7811)
        OpcUaConnection src = cast<OpcUaConnection>(getLentDataProviderSource(constructor_options));
        return new OpcUaDataProvider(src.orig_opts - ("monitored_nodes", "publishing_interval",
            "sampling_interval", "queue_size", "discard_oldest") + {"url": src.real_url}
            + constructor_options, Priv::Token);
    }

    #! Returns the string type for the first data provider type
    static string getType(hash<DataProviderOptionInfo> opt) {
        string type = opt.type[0].getName();
        if (type[0] == "*") {
            splice type, 0, 1;
        }
        return type;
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
    private *hash<string, hash<DataProviderOptionInfo>> getDataProviderConstructorOptionsImpl() {
        return OpcUaDataProvider::ConstructorOptions;
    }

    #! Override to set child data provider capabilities once per child class
    private setChildCapabilities() {
        children_can_support_observers = True;
        children_can_support_messages = True;
    }

    #! this method must return the connection object corresponding to the object's configuration
    private OpcUaConnectionWrapper getImpl(bool connect = True, *hash<auto> rtopts) {
        @debug {
            # the values of sensitive options and the credentials of URLs are masked (qore#9331)
            LoggerWrapper::debug("OpcUaConnection::getImpl() connect: %y rtopts: %y", connect,
                Priv::ConnectionUrlMasker::maskOptions(rtopts, ConnectionScheme.options));
        }
        # ConnectionProvider confines the members and runtime options for code that the host lent the connection to,
        # also when a subclass calls this method directly, as in MqttConnection
        OpcUaConnection src = cast<OpcUaConnection>(getLentTargetSource(rtopts));
        string target = src.real_url;
        int connect_timeout = AbstractOpcUaDataProvider::getConnectTimeout(rtopts.connect_timeout
            ?? src.orig_opts.connect_timeout);
        # issue #4842: one deadline of connect_timeout bounds the discovery of the server's endpoints and the connect
        # (which is also the ping), so a dead, firewalled or stalled OPC UA server cannot hang the connection monitor
        # thread; the discovery that the client made before had no bound (qore#9331)
        date deadline = now_us() + milliseconds(connect_timeout);
        # the wrapper owns the client from here: if the connect fails, its destructor disconnects the client
        OpcUaConnectionWrapper rv(AbstractOpcUaDataProvider::getClient(src.orig_opts + {"url": target} + rtopts,
            logger, deadline, Priv::Token), connect_timeout, Priv::Token);
        if (connect) {
            # the connect is asynchronous, as the client's connect() blocks until it connects or fails without the
            # deadline; the errors of the connection can give the URL with its credentials (qore#9331)
            Priv::ConnectionUrlMasker::call(sub () {
                AbstractOpcUaDataProvider::awaitFutureWithDeadline(rv.client.connectAsync(),
                    AbstractOpcUaDataProvider::getRemainingTimeout(deadline),
                    sprintf("OPC UA connect to %y", Priv::ConnectionUrlMasker::maskUrl(target)));
            }, target);
        }
        return rv;
    }

    #! Called by the constructor to set the real URL
    private setRealUrl(*string url) {
        if (exists url) {
            real_url = url;
            if (url =~ /^opcuatcp:/) {
                real_url =~ s/^opcuatcp:/opc.tcp:/;
            } else if (url =~ /^opcua:/) {
                real_url =~ s/^opcua:/opc.tcp:/;
            }
        }
    }
}
}

# -*- mode: qore; indent-tabs-mode: nil -*-
#! Masking of the credentials of connection URLs and options for the JDBC, Flyway, JMS, MQTT, OPC UA, Kafka and Camel
#! data provider modules

/** ConnectionUrlMasker.qc Copyright 2026 Qore Technologies, s.r.o.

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

# INVARIANT: the JdbcDataProvider, FlywayDataProvider, JakartaJmsDataProvider, MqttDataProvider, OpcUaDataProvider,
# KafkaDataProvider and CamelDataProvider modules each have an identical copy of this file, in the private namespace of
# each module (one rule for the modules, which do not depend on each other); test/ConnectionUrlMasking.qtest checks
# that the copies are the same
namespace Priv {
#! Masks the credentials in the URL of a connection, and in text that can hold that URL, for display (qore#9296)
/** A JDBC URL and the URL of a JMS broker can hold credentials in forms that the URL rules of the connection classes
    of the ConnectionProvider module do not mask: as the values of URL properties (\c ?k=v and \c &k=v, \c ;k=v as with
    SQL Server, Derby and DB2, \c :k=v after the database name as with DB2 and Informix, \c (k=v) as in an Oracle
    descriptor, and in the parameter lists of broker URLs such as <tt>failover:(...)?k=v</tt>), as the password of
    user information after any \c "://" (including each URL of a broker list), and as the password of an Oracle
    driver URL (<tt>jdbc:oracle:thin:user/password\@host</tt>, also behind the subprotocols of a driver that wraps
    the Oracle driver, as in <tt>jdbc:p6spy:oracle:thin:</tt>), also in a text that names such a URL.
    After a \c ";" before the \c "@" of user information (as in <tt>u:12;password\@host</tt>), the text is user
    information as long as it is in the authority of the URL (before any \c "/", \c "?" or \c "#"), except with the
    drivers that read \c ;k=v properties after the host and port, as SQL Server, Spark, Hive, Impala, Athena,
    Databricks, AS400 and Apache Ignite, where an \c "@" in a property is not the end of user information (and a
    \c ";" starts the properties, so that a digit-led password with a \c ";" is not user information there).

    The MQTT, OPC UA and Kafka modules use it for the URLs and options that they give in debug messages
    (maskOptions()), and the Camel module for the endpoints that it gives in errors and route information, where a
    value can also be a Camel raw value (<tt>RAW(...)</tt> or <tt>RAW{...}</tt>), which can have any character
    (qore#9331).

    The value of a property is masked if its name is sensitive (isSensitiveName()); a value in braces, as SQL Server
    allows, is masked up to its closing brace (\c "}}" is a brace in the value), and a value in quotes, as in a JAAS
    configuration, up to its closing quote (a backslash escapes a quote, and a doubled quote is a quote in the
    value), and then, as a driver can take a quote or a brace literally, up to the
    end of the value as for a value without them.  Otherwise, in a URL (maskUrl()), a value ends only at the
    separator that a driver ends it at, which is given by the character before the name: \c "&" after \c "?" or
    \c "&", \c ";" after \c ";" or \c ":", \c ")" after \c "(", \c "," after \c "," (as in a Teradata URL), and
    \c "&" or \c ";" otherwise, so that a raw \c ";", \c "#", \c ")" or space in a value is masked with it; in other
    text (mask()), as the message of an error, a value also ends at \c "&", \c ";", \c ")", \c "#" and white space,
    so that the names in the text after it are scanned too: a raw one of these characters in a credential in a text
    is masked only up to it, unless the URL is known, as with maskMessage(), which replaces the values of the URL and
    their pieces first.  A value that is already masked ends after Mask (in a URL, if a separator that ends the value
    follows it), so that masking a masked text does not change it.

    User information starts after a \c "://" with a user (text without \c "/", \c "?", \c "#", \c "[" or white
    space; a user can have an \c "@", as a driver ends user information at the last \c "@" of the authority) and a
    \c ":" (or a percent-encoded \c "%3A", which a client that decodes the user information before it splits it
    reads as the \c ":"), and its password is masked from the \c ":" up to the last
    \c "@" of the URL (up to the next \c "://", and in a text up to white space) that a host follows (a host name
    or address and an optional port, and then the
    end of the URL or \c "/", \c "?", \c "#", \c ";", \c "," or \c ")", and after digits and a \c ";" or
    \c "?" in the authority any character, so that a space or another character after the host does not hide the
    password), or else up to the last
    \c "@" of the URL, as a password can have any character, also an \c "@", \c "/", \c "?", \c "#", \c "=" or a raw
    \c "://" (with no \c "@" before the next \c "://", up to such an \c "@" of the next URL).  If digits that can be a
    port follow the \c ":", as in \c host:port/path, the text is user information only if such an \c "@" is before
    the query or the properties (the first \c "?" or \c ";"), or is after it and a port or a path follows its host
    (as an \c "@" in the value of a parameter or property, such as <tt>?user=name\@domain</tt>, seldom has).  The
    password of an Oracle driver URL is masked from the \c "/" after the user (which can be quoted) up to the last
    \c "@" of the URL (or after the closing quote of a quoted password that an \c "@" follows), or up to the end of
    the URL if it has no \c "@"; in a text, the URL ends at white space, but not in a quoted user or password.  The
    values of properties and the passwords of user information are found in
    separate scans of the text, and a byte that either scan masks is masked.  In a message, a value of the URL that
    is shorter than 3 characters is not replaced where it is not in a form of the URL, as it would mask the text
    around it.

    The rule masks more than needed rather than less: where an \c "@" that a host follows is in a property value
    after user information or after a port, the text from the password or the port up to it is masked too.

    The text is scanned as bytes: each character that the rule looks for is ASCII, which no byte of a multi-byte
    character of an ASCII-compatible encoding is; each scan is bounded by the URL that it is in, so that the time is
    linear in the length of the text.
*/
class ConnectionUrlMasker {
    public {
        #! The text that replaces each masked value
        const Mask = "<masked>";

        #! The names that are sensitive whatever their form, compared in lower case with \c "_" for \c "-"
        /** The names of \c HttpServer::HttpSensitiveQueryParamNames (HttpServerUtil 1.6), which these modules do not
            depend on, \c pw, and \c logdata (which holds the user and password of a Teradata LDAP logon)
        */
        const SensitiveNames = {
            "code": True, "state": True, "token": True, "access_token": True, "id_token": True,
            "refresh_token": True, "client_secret": True, "password": True, "pwd": True, "secret": True,
            "api_key": True, "apikey": True, "key": True, "sig": True, "signature": True, "x_amz_signature": True,
            "x_amz_credential": True, "x_amz_security_token": True, "x_goog_signature": True,
            "awsaccesskeyid": True, "session": True, "jwt": True, "auth": True, "qorus_token": True,
            "passwd": True, "pw": True, "logdata": True, "client_assertion": True,
        };
    }

    private:internal {
        #! The byte that marks a masked byte while a text is scanned, so that each scan keeps the offsets of the text
        const Fill = chr(1);

        #! The length of Mask
        const MaskLen = 8;

        #! The markers with which a library can replace the parts of a credential in a URL in its message
        const RedactionMarkers = ("********",);

        #! The characters that can follow a masked value in a masked text, other than white space
        const MaskedValueEnds = "&;),#";

        #! The non-ASCII characters that Java's String.equalsIgnoreCase() takes for an ASCII letter, and that
        #! String.toUpperCase() makes ASCII letters of (as a driver that compares names in upper case does)
        const JavaCaseFolds = {
            "ſ": "s",
            "ı": "i",
            "ß": "ss",
            "İ": "i",
            "K": "k",
        };

        #! The text of a message whose credentials cannot be masked
        const Withheld = "<the message is withheld: its credentials could not be masked>";

        #! White space characters
        const WhiteSpace = " \t\r\n\f\v";

        #! The characters after the closing parenthesis or brace of a raw value of a Camel endpoint that end it
        const RawValueStops = "&\"'" + WhiteSpace;

        #! White space characters, each in a string
        const WhiteSpaceChars = (" ", "\t", "\r", "\n", "\f", "\v");

        #! Decimal digits
        const Digits = "0123456789";

        #! The characters of a host name or address and its port
        const HostChars = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-_~%[]:";

        #! The characters that can end an authority after a host and its port
        const PortEnds = "/?#;,)";

        #! The characters that end the authority of a URL after a host in user information after a ";": also a quote
        #! or an angle bracket, as a URL is quoted in a text (and so that a stray one after the host does not hide a
        #! password, also in a URL)
        const AuthorityEnds = PortEnds + "'\"<>";

        #! The last subprotocols of the URLs whose drivers read \c ;k=v properties after the host and port, as
        #! \c jdbc:sqlserver://host:port;user=a\@b, where an "@" in a property is not the end of user information (a
        #! key with a ":" is the last two subprotocols, as \c ignite:thin of Apache Ignite)
        const SemicolonPropertySchemes = {
            "sqlserver": True, "sybase": True, "db2": True, "derby": True, "informix-sqli": True, "as400": True,
            "spark": True, "hive2": True, "impala": True, "awsathena": True, "databricks": True, "ignite:thin": True,
        };

        #! The characters that end a value in a URL, for the character before the name of the value
        const UrlValueStops = {
            "?": "&",
            "&": "&",
            ";": ";",
            ":": ";",
            "(": ")",
            ",": ",",
        };

        #! The characters that end a value in a URL after another character before the name, or at the start
        const UrlDefaultValueStops = "&;";

        #! The characters that end a value in a text
        const TextValueStops = "&;)# \t\r\n\f\v";
    }

    #! Returns @ref True if the value of a property or parameter with the given name is masked
    /** A superset of \c HttpServer::http_is_sensitive_query_param() (HttpServerUtil 1.6) with its default names: a
        name is sensitive, without regard to case, if:
        - it is one of SensitiveNames, with \c "-" and \c "_" taken as the same character
        - it contains \c token, \c secret, \c passw, \c pwd, \c signature, \c credential, \c jaas, \c sasl,
          \c apikey, \c api_key, \c privatekey, \c private_key, \c privkey, \c pvtkey, \c accesskey or \c access_key
          (\c "-" taken as \c "_"), such as \c trustStorePassword, \c jms.password, \c sasl.jaas.config or
          \c OAuthPvtKey
        - it contains \c passcode or \c pass_word, or has \c pw as a part between \c "_" (\c "-" taken as \c "_"),
          such as \c user_pw
        - it ends in \c pass, \c passphrase, \c authorization, \c cookie, \c bearer, \c jwt, \c auth or
          \c sensitive, as with \c HttpServer::http_is_sensitive_key(), or in \c key, such as \c cipher_key,
          \c AccountKey or \c encryptionKey
        - it ends in \c userinfo, \c user_info or \c user.info (\c "-" taken as \c "_"), whose value holds a user
          and a password, such as \c basicAuthUserInfo of Camel or \c basic.auth.user.info of Kafka clients
        - it contains \c verificationcode, \c verification_code or \c verification.code (\c "-" taken as \c "_"),
          whose value is a one-time code, such as \c verificationCode of Camel
        - it has a NUL character, which cannot be compared

        A percent-encoded name is compared as it is decoded, and the characters that Java's
        \c String.equalsIgnoreCase() takes for an ASCII letter (\c "ſ" for \c "s", \c "ı" and \c "İ" for \c "i"
        and the Kelvin sign for \c "k") are compared as that letter, as a driver can compare names so.

        @param name the name of a property or parameter
        @return @ref True if its value is masked
    */
    static bool isSensitiveName(string name) {
        # a name from a text scanned as bytes is compared as UTF-8 if its bytes are UTF-8
        if (name.encoding() != "UTF-8") {
            string utf8 = force_encoding(name, "UTF-8");
            if (utf8.isEncodingValid()) {
                name = utf8;
            }
        }
        try {
            name = decode_url(name);
        } catch () {
            # compared as given
        }
        if (!name.isEncodingValid()) {
            name = force_encoding(name, "ISO-8859-1");
        }
        if (name.encoding() == "UTF-8") {
            foreach hash<auto> i in (JavaCaseFolds.pairIterator()) {
                name = replace(name, i.key, i.value);
            }
        }
        string cmp = replace(name.lwr(), "-", "_");
        # a name with a NUL character cannot be a hash key: it is masked
        if (cmp =~ /\x00/) {
            return True;
        }
        return SensitiveNames{cmp}
            || cmp =~ /token|secret|passw|pwd|signature|credential|jaas|sasl|api_?key|priv(?:ate)?_?key|pvt_?key/
            || cmp =~ /access_?key|passcode|pass_word|(?:^|_)pw(?:_|$)/
            || cmp =~ /(?:pass(?:phrase)?|authorization|cookie|bearer|jwt|auth|sensitive(?:_data)?|key|assertion)$/
            || cmp =~ /user[._]?info$|verification[._]?code/;
    }

    #! Returns a copy of a text that can name a URL, such as the message of an error, with its credentials masked
    /** In a text, the value of a property also ends at \c "&", \c ";", \c ")", \c "#" and white space; see
        maskUrl() for a URL, and maskMessage() for a text that can name a known URL

        @param text the text
        @return \a text with each credential replaced by Mask
    */
    static string mask(string text) {
        list<string> secrets;
        return ConnectionUrlMasker::maskIntern(text, False, \secrets);
    }

    #! Returns a copy of a URL with its credentials masked
    /** In a URL, the value of a property ends only at the separator that a driver ends it at

        @param url the URL
        @return \a url with each credential replaced by Mask
    */
    static string maskUrl(string url) {
        list<string> secrets;
        return ConnectionUrlMasker::maskIntern(url, True, \secrets);
    }

    #! Returns a copy of an option hash for display, as in a debug message, with its credentials masked
    /** The value of an option that \a option_info marks sensitive, or whose name is sensitive (isSensitiveName()), is
        replaced by Mask, as is the value of a key with a sensitive name in a hash at any depth; in a string, the
        credentials that maskUrl() (for a string with \c "://") or mask() finds are masked; an object is given as its
        class name and a binary value as its size, as they can hold credentials that cannot be found, and a value that
        cannot be masked is replaced by Mask (qore#9331)

        @param opts the options
        @param option_info the descriptions of the options, in which a \c sensitive key with a true value marks a
        sensitive option, as in \c DataProvider::DataProviderOptionInfo and \c ConnectionProvider::ConnectionOptionInfo
        @return a copy of \a opts with its credentials masked; @ref nothing if \a opts is @ref nothing
    */
    static *hash<auto> maskOptions(*hash<auto> opts, *hash<auto> option_info) {
        if (!exists opts) {
            return;
        }
        hash<auto> rv = {};
        foreach hash<auto> i in (opts.pairIterator()) {
            rv{i.key} = (option_info{i.key}.sensitive && exists i.value)
                ? Mask
                : ConnectionUrlMasker::maskOptionValue(i.key, i.value);
        }
        return rv;
    }

    #! Returns the hash of the URL of a connection, made from the URL with its credentials masked
    /** The connection classes of the module store it as the parsed URL of the connection, which is given as the
        \c url_hash of the information about the connection; it has no credential, as it is made from the masked URL.
        A JDBC URL is not a URL that \c Qore::parse_url() reads (its scheme, as in \c jdbc:postgresql, has a
        \c ":"), so the parts after the scheme are parsed as the parts of a URL with a valid scheme; the hash has
        no parts if they cannot be parsed so.

        @param url the URL of the connection
        @return a hash with the \c protocol (the text before \c "://", or the driver prefix of a URL without
        \c "://", as \c jdbc:oracle:thin) and the \c host, \c port, \c path and \c username of the masked URL that
        \c Qore::parse_url() finds; never a password
    */
    static hash<auto> parseUrl(string url) {
        string masked = ConnectionUrlMasker::maskUrl(url);
        hash<auto> rv = {};
        *list<*string> m = masked =~ x/^([a-z][a-z0-9_+.\-]*(?::[a-z][a-z0-9_+.\-]*)*):\/\/(.*)$/is;
        if (m) {
            rv.protocol = m[0];
            try {
                hash<auto> h = parse_url("x://" + m[1]);
                rv += h{"username", "host", "port", "path"};
            } catch () {
                # only the protocol is given
            }
        } else if ((*list<*string> p
                = masked =~ x/^([a-z][a-z0-9_+.\-]*(?::[a-z][a-z0-9_+.\-]*)*):(?![0-9]+(?:[\/;?#,]|$))/i)) {
            # a segment that a port follows is a host, as in jdbc:sybase:Tds:host:port, but a segment that a host
            # starting with a digit follows is not (jdbc:sybase:Tds:10.0.0.1:port)
            rv.protocol = p[0];
        }
        # the parts are of the masked URL: no part has a credential, and a password is never given
        remove rv.password;
        return rv;
    }

    #! Returns a text, such as the message of an error, with the credentials of a URL masked
    /** The URL is replaced with its masked form, also in the form that a library gives by replacing each occurrence of
        a part of a credential with a marker, each masked value of the URL and its pieces (see getSecrets()) are
        replaced with Mask, and the result is masked with mask().  A piece of a credential is replaced wherever it is
        in the text, which masks more than needed rather than less.

        The text and the URL are compared as bytes (the URL in the encoding of the text, if it can be converted to
        it), so a text that is not valid in its encoding is masked too.  This method does not throw: if the text
        cannot be masked, a fixed text that names no part of it is returned.

        @param text the text, as the message of an error of a driver or client that the URL was given to; a value
        that is not a string is masked as it is formatted with \c "%y"
        @param urls the URL, or the URLs, as the server URIs of a client; without one, only the credentials that
        mask() finds in \a text are masked
        @return \a text with the credentials masked
    */
    static string maskMessage(auto text, *softlist<string> urls) {
        try {
            string str = text.typeCode() == NT_STRING ? text : sprintf("%y", text);
            foreach string url in (urls) {
                if (url.val()) {
                    str = ConnectionUrlMasker::replaceUrl(str, url);
                }
            }
            return ConnectionUrlMasker::mask(str);
        } catch () {
            return Withheld;
        }
    }

    #! Returns an exception with the credentials of the URL masked
    /** For the exceptions of the drivers and clients that the module gives the URL to, whose messages can name the
        URL or its parts; the error code and the description are masked with maskMessage(), and the argument (which
        can be a Java exception with the unmasked message) is replaced by getArg()

        @param ex the exception
        @param urls the URL, or the URLs, given to the driver or client
        @return the exception information to throw: the masked \c err and \c desc of \a ex, and the \c arg that
        getArg() gives for it
    */
    static hash<auto> maskException(hash<ExceptionInfo> ex, *softlist<string> urls) {
        return {
            "err": ConnectionUrlMasker::maskMessage(ex.err ?? "", urls),
            "desc": ConnectionUrlMasker::maskMessage(ex.desc ?? "", urls),
            "arg": ConnectionUrlMasker::getArg(ex),
        };
    }

    #! Returns the argument of a masked exception: the details of a Java exception that are not a message
    /** @param ex the exception
        @return for a Java exception argument: a hash with its class name in \c class, and, if it gives them (as a
        \c java.sql.SQLException), its SQL state in \c sql_state and its integer vendor error code in
        \c error_code; for the argument of an exception that was masked already, these keys of it; else
        @ref nothing.  The message of the Java exception, which can name the URL, is not given.
    */
    static *hash<auto> getArg(hash<ExceptionInfo> ex) {
        auto arg = ex.arg;
        if (arg.typeCode() == NT_HASH) {
            # the argument of an exception that was masked already
            hash<auto> rv = {};
            if (arg."class".typeCode() == NT_STRING) {
                rv."class" = arg."class";
            }
            if (arg.sql_state.typeCode() == NT_STRING) {
                rv.sql_state = arg.sql_state;
            }
            if (arg.error_code.typeCode() == NT_INT) {
                rv.error_code = arg.error_code;
            }
            return rv ? rv : NOTHING;
        }
        if (!(arg instanceof object)) {
            return;
        }
        hash<auto> rv = {};
        try {
            if (arg.hasCallableMethod("getClass")) {
                auto cls = arg.getClass().getName();
                if (cls.typeCode() == NT_STRING && cls.val()) {
                    rv.class = cls;
                }
            }
            if (arg.hasCallableMethod("getSQLState")) {
                auto state = arg.getSQLState();
                if (state.typeCode() == NT_STRING && state.val()) {
                    rv.sql_state = state;
                }
            }
            if (arg.hasCallableMethod("getErrorCode")) {
                auto code = arg.getErrorCode();
                if (code.typeCode() == NT_INT) {
                    rv.error_code = code;
                }
            }
        } catch () {
            # the details that could be read are given
        }
        return rv ? rv : NOTHING;
    }

    #! Returns the text of a Java exception argument with the credentials of the URL masked
    /** @param ex the exception
        @param urls the URL, or the URLs, given to the driver or client
        @return the masked text that the \c toString() method of the Java exception argument gives, or @ref nothing if
        the argument is not such an object or its text cannot be read
    */
    static *string getArgText(hash<ExceptionInfo> ex, *softlist<string> urls) {
        auto arg = ex.arg;
        if (!(arg instanceof object)) {
            return;
        }
        try {
            if (arg.hasCallableMethod("toString")) {
                return ConnectionUrlMasker::maskMessage(arg.toString(), urls);
            }
        } catch () {
            # the text cannot be read
        }
    }

    #! Returns the forms of server URIs to give to maskMessage() and call() as the known URLs
    /** A client can be given a server URI without a scheme, as \c "user:pass@host:1883", and give it in the error with
        which it refuses it; the credentials of such a URI are not found as it is given (it can be read as the scheme
        \c user), so it is returned with a scheme as well, in which its user information is found as in any URL.  Only
        the callers that know that their URIs are server URIs give their URIs in these forms, as a text such as the
        Camel endpoint \c smtp:user\@host is not one.

        @param uris a server URI, or a list of them; the values that are not strings are left out
        @param schemes the schemes of the client's server URIs (see hasClientScheme())

        @return the server URIs that are strings, each one that does not start with a scheme of the client and
        \c "://" with a scheme first, also one with a \c "://" in its password, and then as it is (qore#9331); the
        form with a scheme comes first, as the form as it is can be read as a URL whose scheme ends at the first
        \c "://" of its password (as \c u:pw1://x://y\@host), whose masked form gives a part of the password and is
        no longer the text that the form with a scheme finds; a URI that starts with another scheme is a user and a
        password that starts with \c "//" (as \c u://pw\@host), which the client reads as a URI with an unknown
        scheme and gives in its error
    */
    static list<string> getServerUriForms(auto uris, *softlist<string> schemes) {
        list<string> rv = ();
        foreach auto uri in (uris) {
            if (uri.typeCode() != NT_STRING || !uri.val()) {
                continue;
            }
            # a URI without a scheme of the client, also one with a "://" in its password (as u:a://pw\@host:1883) or
            # whose user looks like a scheme as its password starts with "//" (as u://pw\@host:1883) (qore#9331)
            if (!ConnectionUrlMasker::hasClientScheme(uri, schemes)) {
                rv += "x://" + uri;
            }
            rv += uri;
        }
        return rv;
    }

    #! Returns a server URI for display with its credentials masked, also one without a scheme
    /** A client can be given a server URI without a scheme, as \c "user:pass\@host:1883", whose credentials maskUrl()
        does not find as it is given (see getServerUriForms()). A byte of the URI is masked if it is masked in any of
        these readings of it (qore#9331):
        - as a URL;
        - as a URI without a scheme (masked as the URL that it is with a scheme), if it does not start with one of the
          client's schemes, as it can be a user whose password starts with \c "//" (as \c u://pw\@host, which the
          client reads as a URI with the unknown scheme \c u);
        - with its user information ending at its last \c "@" (after the scheme and \c "://" if it starts with one of
          the client's schemes), as the host of a server URI has no \c "@", so that an \c "@" in the user or the
          password and a \c "://" in the password are masked with it

        A user that is one of the client's schemes with a password that starts with \c "//" (as \c tcp://pw\@host)
        cannot be told from a URI with that scheme, and is masked as one; an \c "@" in the path or the query of a URI
        without user information masks the text from the first \c ":" to it, as a password would be

        @param uri the server URI
        @param schemes the schemes of the client's server URIs (see hasClientScheme())

        @return \a uri with its credentials masked
    */
    static string maskServerUri(string uri, *softlist<string> schemes) {
        string enc = uri.isEncodingValid() ? uri.encoding() : "ISO-8859-1";
        string b = force_encoding(uri, "ISO-8859-1");
        list<string> found = ();
        list<string> secrets;
        return ConnectionUrlMasker::render(b, ConnectionUrlMasker::getServerUriFill(b, schemes, \found), enc, found,
            \secrets);
    }

    #! Returns a message with the credentials of server URIs masked
    /** As maskMessage() with the forms of getServerUriForms(), but each server URI in the message is also replaced with
        its masked form from maskServerUri(), and each value that maskServerUri() masks in it (with its decoded forms
        and its pieces) with Mask, so that the credentials of a URI that is not read as a URL (as one whose password
        has an \c "@" and a \c "://") are masked as well (qore#9331)

        @param text the message (a value that is not a string is formatted with \c "%y")
        @param uris a server URI, or a list of them; the values that are not strings are left out
        @param schemes the schemes of the client's server URIs (see hasClientScheme())

        @return \a text with the credentials masked; Withheld if they cannot be masked
    */
    static string maskServerMessage(auto text, auto uris, *softlist<string> schemes) {
        try {
            string str = text.typeCode() == NT_STRING ? text : sprintf("%y", text);
            foreach auto uri in (uris) {
                if (uri.typeCode() == NT_STRING && uri.val()) {
                    str = ConnectionUrlMasker::replaceServerUri(str, uri, schemes);
                }
            }
            return ConnectionUrlMasker::maskMessage(str, ConnectionUrlMasker::getServerUriForms(uris, schemes));
        } catch () {
            return Withheld;
        }
    }

    #! Calls code that gives server URIs to a client, and throws its exception with their credentials masked
    /** As call(), with the masking of maskServerMessage()

        @param c the code to call
        @param uris a server URI, or a list of them, given to the client
        @param schemes the schemes of the client's server URIs (see hasClientScheme())

        @return the value that \a c returns

        @throw any exception that \a c throws, with its error code and description masked with maskServerMessage()
        and its argument replaced as with maskException()
    */
    static auto callServer(code<auto()> c, auto uris, *softlist<string> schemes) {
        try {
            return c();
        } catch (hash<ExceptionInfo> ex) {
            rethrow ConnectionUrlMasker::maskServerMessage(ex.err ?? "", uris, schemes),
                ConnectionUrlMasker::maskServerMessage(ex.desc ?? "", uris, schemes), ConnectionUrlMasker::getArg(ex);
        }
    }

    #! Returns @ref True if the URI starts with a scheme and \c "://"
    static bool hasScheme(string uri) {
        return uri =~ /^[a-z][a-z0-9+.\-]*:\/\//i;
    }

    #! Returns @ref True if the server URI starts with one of the schemes of the client and \c "://"
    /** A server URI without a scheme whose password starts with \c "//" (as \c u://pw\@host) looks like one with
        the scheme \c u and a user without a password; the schemes that the client takes tell the two apart

        @param uri the server URI
        @param schemes the schemes of the client's server URIs, compared without regard to case; without any, a
        URI that starts with any scheme and \c "://" is taken to have one (see hasScheme())

        @return @ref True if \a uri starts with one of \a schemes (or with any scheme if \a schemes is empty) and
        \c "://"
    */
    static bool hasClientScheme(string uri, *softlist<string> schemes) {
        if (!schemes) {
            return ConnectionUrlMasker::hasScheme(uri);
        }
        int sep = uri.find("://");
        if (sep <= 0) {
            return False;
        }
        string scheme = uri.substr(0, sep).lwr();
        foreach string s in (schemes) {
            if (s.lwr() == scheme) {
                return True;
            }
        }
        return False;
    }

    #! Returns the bytes of a server URI with each byte of its credentials replaced by Fill
    /** A byte is masked if it is masked in any reading of the URI: as a URL; as a URI without a scheme if it does not
        start with one of the client's schemes (see hasClientScheme()); and with its user information up to its last
        \c "@", as the host of a server URI has no \c "@" (qore#9331)

        @param b the bytes of the URI, as an ISO-8859-1 string
        @param schemes the schemes of the client's server URIs
        @param found the values that the scans find are added to it, the parts of each one between its
        \c "://", which a client can give alone, and each of them without the \c "/" characters that it starts
        with, as the password \c "//pw" of <tt>u://pw\@host</tt>, which a client that reads the URI with its scheme
        gives as the user information \c "pw" (qore#9331)
    */
    private:internal static string getServerUriFill(string b, *softlist<string> schemes,
            reference<list<string>> found) {
        string u = ConnectionUrlMasker::getFill(b, True, \found);
        int start = 0;
        if (ConnectionUrlMasker::hasClientScheme(b, schemes)) {
            start = b.find("://") + 3;
        } else {
            u = ConnectionUrlMasker::union(u,
                ConnectionUrlMasker::getFill(ConnectionUrlMasker::bytes("x://") + b, True, \found).substr(4));
        }
        u = ConnectionUrlMasker::union(u, ConnectionUrlMasker::getServerUserInfoFill(b, start, \found));
        list<string> parts = ();
        foreach string value in (found) {
            list<string> forms = (value,);
            if (value.find("://") >= 0) {
                forms += select value.split("://"), $1.val();
            }
            foreach string form in (forms) {
                if (form != value) {
                    parts += form;
                }
                *string rest = (form =~ x/^\/+(.+)$/s)[0];
                if (rest) {
                    parts += rest;
                }
            }
        }
        found += parts;
        return u;
    }

    #! Returns the bytes of a server URI with the password of its user information up to its last "@" replaced by Fill
    /** @param b the bytes of the URI, as an ISO-8859-1 string
        @param start the offset of its user information (after its scheme and \c "://", if it has one of the client)
        @param found the password is added to it

        @return \a b with the bytes after the first \c ":" of its user information, which ends at its last \c "@",
        replaced by Fill; \a b if it has no such password
    */
    private:internal static string getServerUserInfoFill(string b, int start, reference<list<string>> found) {
        int at = b.rfind("@");
        if (at <= start) {
            return b;
        }
        int colon = b.find(":", start);
        if (colon < 0 || colon + 1 >= at) {
            return b;
        }
        found += b.substr(colon + 1, at - colon - 1);
        return ConnectionUrlMasker::fill(b, ((colon + 1, at),));
    }

    #! Replaces a server URI, the URI without its scheme and its masked values and their pieces in a text
    private:internal static string replaceServerUri(string text, string uri, *softlist<string> schemes) {
        string enc = text.encoding();
        if (uri.encoding() != enc) {
            try {
                uri = convert_encoding(uri, enc);
            } catch () {
                # the text is compared as the bytes that it has
            }
        }
        string b = ConnectionUrlMasker::bytes(text);
        string ub = ConnectionUrlMasker::bytes(uri);
        list<string> found = ();
        list<string> values = ();
        string masked = ConnectionUrlMasker::render(ub, ConnectionUrlMasker::getServerUriFill(ub, schemes, \found),
            "ISO-8859-1", found, \values);
        b = replace(b, ub, masked);
        # the URI without its scheme, as a client can give it so
        int sep = ub.find("://");
        int msep = masked.find("://");
        if (sep >= 0 && sep == msep && ub.substr(0, sep) == masked.substr(0, msep)) {
            string rest = ub.substr(sep + 3);
            string masked_rest = masked.substr(msep + 3);
            if (rest.val() && rest != masked_rest) {
                b = replace(b, rest, masked_rest);
            }
        }
        foreach string secret in (ConnectionUrlMasker::getSecretPieces(values, 3)) {
            b = replace(b, ConnectionUrlMasker::bytes(secret), Mask);
        }
        return force_encoding(b, enc);
    }

    #! Calls code that gives the URL to a driver or client, and throws its exception with the URL masked
    /** @param c the code to call
        @param urls the URL, or the URLs (as the server URIs of a client), that \a c gives to the driver or client;
        without one, only the credentials that mask() finds in the description are masked
        @return the value that \a c returns

        @throw any exception that \a c throws, with its error code and description masked and its argument replaced
        as with maskException(); it is rethrown, so it keeps the call stack of \a c, and the original exception is
        not chained to it
    */
    static auto call(code<auto()> c, *softlist<string> urls) {
        try {
            return c();
        } catch (hash<ExceptionInfo> ex) {
            hash<auto> masked = ConnectionUrlMasker::maskException(ex, urls);
            rethrow masked.err, masked.desc, masked.arg;
        }
    }

    #! Returns an option value for display with its credentials masked (see maskOptions())
    private:internal static auto maskOptionValue(string name, auto value) {
        if (!exists value) {
            return value;
        }
        try {
            if (ConnectionUrlMasker::isSensitiveName(name)) {
                return Mask;
            }
            switch (value.typeCode()) {
                case NT_STRING:
                    return value =~ /:\/\// ? ConnectionUrlMasker::maskUrl(value) : ConnectionUrlMasker::mask(value);
                case NT_HASH: {
                    hash<auto> rv = {};
                    foreach hash<auto> i in (value.pairIterator()) {
                        rv{i.key} = ConnectionUrlMasker::maskOptionValue(i.key, i.value);
                    }
                    return rv;
                }
                case NT_LIST:
                    return map ConnectionUrlMasker::maskOptionValue(name, $1), value;
                case NT_OBJECT:
                    return sprintf("<%s object>", value.className());
                case NT_BINARY:
                    return sprintf("<binary: %d bytes>", value.size());
            }
            return value;
        } catch () {
            # a value that cannot be masked is not given
            return Mask;
        }
    }

    #! Replaces the URL, its redacted forms and its masked values and their pieces in a text, comparing bytes
    private:internal static string replaceUrl(string text, string url) {
        string enc = text.encoding();
        if (url.encoding() != enc) {
            try {
                url = convert_encoding(url, enc);
            } catch () {
                # the URL cannot be given in the encoding of the text: the text is compared in the encoding of the URL
                try {
                    text = convert_encoding(text, url.encoding());
                    enc = text.encoding();
                } catch () {
                    # compared as the bytes that they have
                }
            }
        }
        string b = ConnectionUrlMasker::bytes(text);
        string ub = ConnectionUrlMasker::bytes(url);
        string masked_url = ConnectionUrlMasker::bytes(ConnectionUrlMasker::maskUrl(url));
        b = replace(b, ub, masked_url);
        # the URL without its scheme, as a client gives a server URI that it was given without one, in the form of
        # getServerUriForms(): a password too short to be one of the pieces that getSecrets() returns is masked so
        # as well (qore#9331)
        {
            int sep = ub.find("://");
            int msep = masked_url.find("://");
            # only if the URL and its masked form have the same scheme (a value with "://" can come first)
            if (sep >= 0 && sep == msep && ub.substr(0, sep) == masked_url.substr(0, msep)) {
                string rest = ub.substr(sep + 3);
                string masked_rest = masked_url.substr(msep + 3);
                if (rest.val() && rest != masked_rest) {
                    b = replace(b, rest, masked_rest);
                }
            }
        }
        # a library can redact the URL in its message by replacing each occurrence of a part of a credential with a
        # marker (as Flyway, which replaces the value of a password property up to its first ";" or "&" wherever it
        # occurs in the URL): such a form of the URL is replaced with the masked URL too
        foreach string part in (ConnectionUrlMasker::getSecretParts(url, 1)) {
            string pb = ConnectionUrlMasker::bytes(part);
            foreach string marker in (RedactionMarkers) {
                string form = replace(ub, pb, marker);
                if (form != ub) {
                    b = replace(b, form, masked_url);
                }
            }
        }
        foreach string secret in (ConnectionUrlMasker::getSecrets(url)) {
            b = replace(b, ConnectionUrlMasker::bytes(secret), Mask);
        }
        return force_encoding(b, enc);
    }

    #! Returns the bytes of a string as an ISO-8859-1 string, in which each byte is a valid character
    private:internal static string bytes(string str) {
        return force_encoding(str, "ISO-8859-1");
    }

    #! Returns the values that maskUrl() masks in a URL, their decoded forms and their pieces, longest first
    /** A driver or library can redact the URL in its message with a rule of its own that masks only a part of a value
        (as Flyway, which masks a braced SQL Server value only up to its first \c ";"), or give a value as it is
        percent-decoded, so the percent-decoded form of each value and the pieces of each between the characters where
        such a rule can end a value (\c ";", \c "&", \c ",", \c ")", \c "#" and white space) are returned as well,
        with the text of a braced value without its braces and with each \c "}}" as \c "}", and, for a value whose
        percent-encoded bytes are not valid UTF-8, the decoded ASCII text between the bytes that are not ASCII (a
        library that decodes it gives such a byte as another character)

        @param url the URL
        @return the masked values of \a url, their decoded forms and their pieces with at least 3 characters, longest
        first, so that a value that holds another is replaced first
    */
    static list<string> getSecrets(string url) {
        return ConnectionUrlMasker::getSecretParts(url, 3);
    }

    #! Returns the values that maskUrl() masks in a URL, their decoded forms and their pieces, longest first
    /** @param url the URL
        @param min_len the minimum length of a piece
    */
    private:internal static list<string> getSecretParts(string url, int min_len) {
        list<string> found = ();
        ConnectionUrlMasker::maskIntern(url, True, \found);
        return ConnectionUrlMasker::getSecretPieces(found, min_len);
    }

    #! Returns masked values, their decoded forms and their pieces, longest first
    /** @param found the masked values
        @param min_len the minimum length of a piece
    */
    private:internal static list<string> getSecretPieces(list<string> found, int min_len) {
        # the pieces by their length
        hash<string, hash<string, bool>> by_len = {};
        foreach string secret in (found) {
            list<string> forms = (secret,);
            if (secret.length() > 1 && secret[0] == "{") {
                string inner = secret[secret.length() - 1] == "}"
                    ? secret.substr(1, secret.length() - 2)
                    : secret.substr(1);
                forms += inner;
                string unescaped = replace(inner, "}}", "}");
                if (unescaped != inner) {
                    forms += unescaped;
                }
            }
            if (ConnectionUrlMasker::isRawValue(secret, 0)) {
                # Camel gives a raw value without "RAW(" and ")" (or "RAW{" and "}") in its messages (qore#9331)
                string close = secret[3] == "(" ? ")" : "}";
                forms += secret[secret.length() - 1] == close && secret.length() > 4
                    ? secret.substr(4, secret.length() - 5)
                    : secret.substr(4);
            }
            try {
                string decoded = decode_url(secret);
                if (decoded != secret) {
                    forms += decoded;
                }
            } catch () {
                # the percent-encoded bytes are not valid UTF-8: the ASCII text between them
                forms += ConnectionUrlMasker::getDecodedAsciiRuns(secret);
            }
            foreach string form in (forms) {
                # a form that is not valid in its encoding is split as bytes, also at the bytes that are not ASCII
                list<string> pieces = form.isEncodingValid()
                    ? ((form =~ x/([^;&,)#@"\s]+)/g) ?? ())
                    : (map force_encoding($1, form.encoding()),
                        (ConnectionUrlMasker::bytes(form) =~ x/([^;&,)#@"\s\x80-\xff]+)/g) ?? ());
                foreach string piece in ((form,) + pieces) {
                    int l = piece.length();
                    if (l >= min_len) {
                        by_len{l}{piece} = True;
                    }
                }
            }
        }
        list<string> rv = ();
        foreach int l in (sort_descending(map $1.toInt(), keys by_len)) {
            rv += keys by_len{l};
        }
        return rv;
    }

    #! Returns the runs of decoded ASCII text of a percent-encoded value between its bytes that are not ASCII
    private:internal static list<string> getDecodedAsciiRuns(string value) {
        string b = ConnectionUrlMasker::bytes(value);
        int len = b.length();
        list<string> rv = ();
        string run = "";
        for (int i = 0; i < len; ++i) {
            string c = b[i];
            int code;
            if (c == "%" && i + 2 < len && b.substr(i + 1, 2) =~ /^[0-9a-fA-F]{2}$/) {
                code = b.substr(i + 1, 2).toInt(16);
                c = code < 0x80 ? chr(code) : "";
                i += 2;
            } else {
                code = ord(c);
            }
            if (code < 0x80) {
                run += c;
            } else if (run.val()) {
                rv += run;
                run = "";
            }
        }
        if (run.val()) {
            rv += run;
        }
        return rv;
    }

    #! Masks the credentials in a text, and adds each masked value to a list
    /** The text is scanned as bytes (as ISO-8859-1), and the result and the values are given in the encoding of the
        text
    */
    private:internal static string maskIntern(string text, bool url, reference<list<string>> secrets) {
        string enc = text.isEncodingValid() ? text.encoding() : "ISO-8859-1";
        string b = force_encoding(text, "ISO-8859-1");
        list<string> found = ();
        return ConnectionUrlMasker::render(b, ConnectionUrlMasker::getFill(b, url, \found), enc, found, \secrets);
    }

    #! Returns the bytes of a text with each byte that a scan masks replaced by Fill
    /** The values of properties and the passwords of user information are found in separate scans of the text, as a
        sensitive name with "=" can be in a password and an "@" in the value of a property: a byte that either scan
        masks is masked

        @param b the bytes of the text, as an ISO-8859-1 string
        @param url if the text is a URL
        @param found the values that the scans find are added to it

        @return \a b with each masked byte replaced by Fill
    */
    private:internal static string getFill(string b, bool url, reference<list<string>> found) {
        return ConnectionUrlMasker::union(ConnectionUrlMasker::maskProperties(b, url, \found),
            ConnectionUrlMasker::maskUserInfo(b, url, \found));
    }

    #! Returns the bytes of a text with each byte that is Fill in either of two filled forms of it replaced by Fill
    private:internal static string union(string a, string c) {
        if (a == c) {
            return a;
        }
        int len = a.length();
        string u = a.substr(0, 0);
        for (int i = 0; i < len; ++i) {
            u += (c[i] == Fill) ? Fill : a[i];
        }
        return u;
    }

    #! Returns a text with each run of masked bytes replaced with Mask
    /** @param b the bytes of the text, as an ISO-8859-1 string
        @param u \a b with each masked byte replaced by Fill
        @param enc the encoding of the text
        @param found the values that the scans found
        @param secrets each run of masked bytes and each value in \a found are added to it, in \a enc

        @return the text in \a enc with each run of masked bytes replaced with Mask
    */
    private:internal static string render(string b, string u, string enc, list<string> found,
            reference<list<string>> secrets) {
        int len = b.length();
        # each run of masked bytes is replaced with Mask, and the bytes of the text there are a value
        string rv = b.substr(0, 0);
        int copied = 0;
        int pos = 0;
        while ((pos = u.find(Fill, pos)) >= 0) {
            int e = pos + 1;
            while (e < len && u[e] == Fill) {
                ++e;
            }
            rv += b.substr(copied, pos - copied) + Mask;
            secrets += force_encoding(b.substr(pos, e - pos), enc);
            copied = pos = e;
        }
        rv += b.substr(copied);
        foreach string secret in (found) {
            secrets += force_encoding(secret, enc);
        }
        return force_encoding(rv, enc);
    }

    #! Returns the text with the bytes of the given ranges ([start, end), in order and apart) marked as masked
    private:internal static string fill(string text, list<list<int>> ranges) {
        if (!ranges) {
            return text;
        }
        string rv = text.substr(0, 0);
        int copied = 0;
        foreach list<int> r in (ranges) {
            rv += text.substr(copied, r[0] - copied) + strmul(Fill, r[1] - r[0]);
            copied = r[1];
        }
        return rv + text.substr(copied);
    }

    #! Masks the password of the user information after each "://" and after each Oracle driver prefix
    /** Each scan is bounded by the URL that it is in, and the password that runs on into the URLs after its own is
        found from the URLs after it, which are scanned once, so that the time is linear in the length of the text
    */
    private:internal static string maskUserInfo(string text, bool url, reference<list<string>> secrets) {
        int len = text.length();
        # the starts of Oracle URLs, after their driver prefix; each Oracle URL is scanned up to the next one
        list<int> oracle = ();
        string lc = text.lwr();
        int pos = 0;
        while ((pos = lc.find("jdbc:", pos)) >= 0) {
            # the driver prefix, also after the subprotocols of a driver that wraps the Oracle driver, as in
            # jdbc:p6spy:oracle:thin:, jdbc:log4jdbc:oracle:thin: and jdbc:otel:oracle:thin:
            *list<*string> m = lc.substr(pos + 5, 256) =~ x/^((?:[a-z0-9_.+\-]+:)*?oracle:[a-z0-9]+:)/;
            if (m && (!pos || lc[pos - 1] !~ /[a-z0-9_]/)) {
                oracle += pos + 5 + m[0].length();
            }
            pos += 5;
        }
        list<list<int>> ranges = ();
        for (int i = 0; i < oracle.size(); ++i) {
            int limit = i + 1 < oracle.size() ? oracle[i + 1] : len;
            *list<int> r = ConnectionUrlMasker::getOraclePassword(text, oracle[i], limit, url);
            if (r) {
                secrets += text.substr(r[0], r[1] - r[0]);
                ranges += (r,);
            }
        }
        text = ConnectionUrlMasker::fill(text, ranges);

        # each URL after a "://" ends at the next "://" and, in a text, at white space
        list<int> seps = ();
        pos = 0;
        while ((pos = text.find("://", pos)) >= 0) {
            seps += pos;
            pos += 3;
        }
        int n = seps.size();
        if (!n) {
            return text;
        }
        list<int> ends = ();
        for (int k = 0; k < n; ++k) {
            int end = k + 1 < n ? seps[k + 1] : len;
            if (!url) {
                for (int i = seps[k] + 3; i < end; ++i) {
                    if (WhiteSpace.contains(text[i])) {
                        end = i;
                        break;
                    }
                }
            }
            ends += end;
        }
        # the "@" that ends a password that runs on into the URL with the given index: the "@" of the first URL from
        # it on that has one, when each of them ends at the next "://"
        list<int> chained = map -1, xrange(n);
        for (int k = n - 1; k >= 0; --k) {
            int at = ConnectionUrlMasker::getUserInfoEnd(text, seps[k] + 3, ends[k], False);
            if (at < 0 && k + 1 < n && ends[k] == seps[k + 1]) {
                at = chained[k + 1];
            }
            chained[k] = at;
        }

        ranges = ();
        int masked_to = 0;
        for (int k = 0; k < n; ++k) {
            # a "://" in a masked password does not start a URL
            if (seps[k] < masked_to) {
                continue;
            }
            *list<int> r = ConnectionUrlMasker::getPassword(text, k, seps, ends, chained);
            if (r) {
                secrets += text.substr(r[0], r[1] - r[0]);
                ranges += (r,);
                masked_to = r[1];
            }
        }
        return ConnectionUrlMasker::fill(text, ranges);
    }

    #! Returns the range of the password of the user information of the URL with the given index, if it has one
    private:internal static *list<int> getPassword(string text, int k, list<int> seps, list<int> ends,
            list<int> chained) {
        int n = seps.size();
        # the user: the text up to the first ":", without "/", "?", "#", "[" (an IPv6 address) or white space; it can
        # have an "@", as drivers end user information at the last "@" of the authority (as in admin\@server:pw\@host);
        # the ":" can be the first one of the next "://", when the password starts with "//"
        int start = seps[k] + 3;
        int stop = (k + 1 < n && ends[k] == seps[k + 1]) ? ends[k] + 1 : ends[k];
        int colon = -1;
        # a percent-encoded ":" ("%3A") ends the user too, as a client that decodes the user information before it
        # splits it (as java.net.URI.getUserInfo()) reads the rest as the password (qore#9331); digits after it are
        # read as after a ":", so a host with an encoded ":" and a port before a path is not taken for user information
        for (int i = start; i < stop; ++i) {
            string c = text[i];
            if (c == ":") {
                colon = i;
                break;
            }
            if (c == "%" && text.substr(i + 1, 2).upr() == "3A") {
                colon = i + 2;
                break;
            }
            if ("/?#[".contains(c) || WhiteSpace.contains(c)) {
                return;
            }
        }
        if (colon < 0) {
            return;
        }
        # the URL that the password starts in: the next one when the ":" is the first one of its "://" (a password
        # that starts with "//") or when the password starts with its "://" (as in u:://pw\@host) (qore#9331)
        int u = ((colon == ends[k] || colon + 1 == ends[k]) && k + 1 < n && ends[k] == seps[k + 1]) ? k + 1 : k;
        int pw = colon + 1;
        int end = ends[u];
        # digits after the ":" that end the authority can be a port, as in host:port/path or host:port;k=v; not when
        # the password starts in the next URL, as a ":" before "//" is not the one of a port (qore#9331)
        int p = pw;
        while (p < end && Digits.contains(text[p])) {
            ++p;
        }
        int at;
        if (u == k && (p == end || PortEnds.contains(text[p]))) {
            # the text is user information only if an "@" that a host follows is before the query or the properties
            # (the first "?" or ";"), or is after it and a port or a path follows its host (as an "@" in the value of
            # a parameter or property seldom is), or it is still in the authority of the URL
            int q = pw;
            while (q < end && text[q] != "?" && text[q] != ";") {
                ++q;
            }
            at = ConnectionUrlMasker::getUserInfoEnd(text, pw, q, False);
            if (at < 0 && q < end) {
                # the text is still the authority of the URL after a ";" with no path before it, as drivers and
                # Qore::parse_url() read it (as in u:12;pw\@host), unless the driver reads ;k=v properties there;
                # after a "?", it is taken for the authority if no "=" is before the next "@" (as in u:12?pw\@host,
                # where a password that starts with digits and then a "?" would otherwise be shown as a port and a
                # query)
                *string authority_ends;
                int next_at = text.find("@", q);
                if (!text.substr(pw, q - pw).regex("[/#]")
                    && ((text[q] == ";" && !ConnectionUrlMasker::hasSemicolonProperties(text, seps[k]))
                        || (text[q] == "?" && next_at > q && next_at < end
                            && !text.substr(q, next_at - q).regex("=")))) {
                    authority_ends = AuthorityEnds;
                }
                at = ConnectionUrlMasker::getUserInfoEnd(text, q + 1, end, True, authority_ends);
            }
        } else {
            at = ConnectionUrlMasker::getUserInfoEnd(text, pw, end, False);
            # a password can have a raw "://": the user information then ends in a URL after it
            if (at < 0 && u + 1 < n && end == seps[u + 1]) {
                at = chained[u + 1];
            }
        }
        if (at <= pw) {
            return;
        }
        return (pw, at);
    }

    #! Returns @ref True if the driver of the URL whose "://" is at the given offset reads \c ;k=v properties after
    #! the host and port (its last subprotocol is one of SemicolonPropertySchemes, also after the subprotocols of a
    #! driver that wraps it)
    private:internal static bool hasSemicolonProperties(string text, int sep) {
        int start = sep;
        while (start > 0 && text[start - 1] =~ /^[a-zA-Z0-9+.:\-]$/) {
            --start;
        }
        list<string> parts = text.substr(start, sep - start).lwr().split(":");
        if (!parts) {
            return False;
        }
        int n = parts.size();
        return (SemicolonPropertySchemes{parts[n - 1]} ?? False)
            || (n > 1 && (SemicolonPropertySchemes{parts[n - 2] + ":" + parts[n - 1]} ?? False));
    }

    #! Returns the offset of the "@" that ends user information in the given range, or -1 if it has no "@"
    /** The last "@" that a host follows (a host name or address, an optional port, and then the end of the range or
        a character that ends an authority), or else, unless \a host_and_more, the last "@"

        @param host_and_more if @ref True, only an "@" that a host and then a port or a path follow, or, with
        \a authority_ends, an "@" in the authority of the URL (before any "/", "?" or "#") that a host follows,
        whatever follows the host (as a driver ends user information at the last "@" of the authority, and a
        character after the host, such as a space, must not hide the password before it)
        @param authority_ends if the range starts in the authority of the URL: the characters that end it after a
        host (if given, the range is scanned as an authority)
    */
    private:internal static int getUserInfoEnd(string text, int from, int end, bool host_and_more,
            *string authority_ends) {
        int last = -1;
        int host = -1;
        bool in_authority = exists authority_ends;
        for (int pos = from; pos < end; ++pos) {
            if (text[pos] != "@") {
                if ("/?#".contains(text[pos])) {
                    in_authority = False;
                }
                continue;
            }
            last = pos;
            int j = pos + 1;
            while (j < end && HostChars.contains(text[j])) {
                ++j;
            }
            if (j > pos + 1) {
                if (host_and_more
                    ? ((j < end && text[j] == "/") || text.substr(pos + 1, j - pos - 1) =~ /:[0-9]+$/
                        || in_authority)
                    : (j == end || PortEnds.contains(text[j]))) {
                    host = pos;
                }
            }
            # the host chars scanned contain no "@"
            pos = j - 1;
        }
        return (host >= 0 || host_and_more) ? host : last;
    }

    #! Returns the range of the password of an Oracle driver URL (user/password\@connect) that starts at the given
    #! offset and ends before \a limit, if it has one
    private:internal static *list<int> getOraclePassword(string text, int start, int limit, bool url) {
        # in a text, the URL ends at white space, but not in a quoted user or a quoted password
        int full = limit;
        if (!url) {
            int from = start;
            if (start < full && text[start] == "\"") {
                int q = text.find("\"", start + 1);
                if (q >= 0 && q < full) {
                    from = q + 1;
                }
            }
            limit = ConnectionUrlMasker::getWhiteSpace(text, from, full);
        }
        # the "/" after the user, which can be quoted; else, as with a quote that is not closed before the "/", the
        # first "/"; no user information before an "@"
        int slash = -1;
        if (start < limit && text[start] == "\"") {
            int q = text.find("\"", start + 1);
            if (q >= 0 && q < limit) {
                slash = ConnectionUrlMasker::getOracleUserEnd(text, q + 1, limit);
            }
        }
        if (slash < 0) {
            slash = ConnectionUrlMasker::getOracleUserEnd(text, start, limit);
        }
        if (slash < 0) {
            return;
        }
        int pw = slash + 1;
        int end = -1;
        if (!url && pw < limit && text[pw] == "\"") {
            # in a text, a quoted password with white space ends at its closing quote
            int q = text.find("\"", pw + 1);
            if (q >= limit && q < full) {
                limit = ConnectionUrlMasker::getWhiteSpace(text, q + 1, full);
            }
        }
        # the first offset where an "@" can end the password: after the closing quote of a quoted password, so that
        # an "@" in the quotes does not
        int at_from = pw;
        if (pw < limit && text[pw] == "\"") {
            # a quoted password ends at its closing quote, if an "@" follows it; unclosed, at the end
            end = text.find("\"", pw + 1);
            end = (end < 0 || end >= limit) ? limit : end + 1;
            if (end < limit && text[end] != "@") {
                at_from = end;
                end = -1;
            }
        }
        if (end < 0) {
            # the password ends at the last "@" of the URL, as with the password of user information
            for (int j = limit - 1; j >= at_from; --j) {
                if (text[j] == "@") {
                    end = j;
                    break;
                }
            }
            if (end < 0) {
                # without an "@", as in a URL that a driver gives back in its error, up to the end of the URL
                end = limit;
            }
        }
        if (end == pw) {
            return;
        }
        return (pw, end);
    }

    #! Returns the offset of the first white space character in the given range, or its end
    private:internal static int getWhiteSpace(string text, int from, int end) {
        for (int i = from; i < end; ++i) {
            if (WhiteSpace.contains(text[i])) {
                return i;
            }
        }
        return end;
    }

    #! Returns the offset of the "/" that ends the user of an Oracle driver URL, or -1 if an "@" or the end of the URL
    #! comes first
    private:internal static int getOracleUserEnd(string text, int from, int limit) {
        for (int i = from; i < limit; ++i) {
            string c = text[i];
            if (c == "/") {
                return i;
            }
            if (c == "@") {
                return -1;
            }
        }
        return -1;
    }

    #! Masks the values of the properties and parameters with a sensitive name
    private:internal static string maskProperties(string text, bool url, reference<list<string>> secrets) {
        # in the encoding of the text, so that appending the text does not convert it
        string rv = text.substr(0, 0);
        int len = text.length();
        # the text before this offset is in rv
        int copied = 0;
        int i = 0;
        while (i < len) {
            string prev = i ? text[i - 1] : "";
            if (i && !ConnectionUrlMasker::isSeparator(prev)) {
                ++i;
                continue;
            }
            # a name, then optional white space and "="
            int j = i;
            while (j < len && !ConnectionUrlMasker::isNameStop(text[j])) {
                ++j;
            }
            if (j == i) {
                ++i;
                continue;
            }
            int k = j;
            while (k < len && (text[k] == " " || text[k] == "\t")) {
                ++k;
            }
            if (k == len || text[k] != "=") {
                i = j;
                continue;
            }
            int v = k + 1;
            while (v < len && (text[v] == " " || text[v] == "\t")) {
                ++v;
            }
            if (!ConnectionUrlMasker::isSensitiveName(text.substr(i, j - i))) {
                # the value is scanned too: it can hold a URL with its own properties
                i = v;
                continue;
            }
            string stops = url ? (UrlValueStops{prev} ?? UrlDefaultValueStops) : TextValueStops;
            # a masked value, as in a text that is masked again, ends after the mask, so that masking a masked text
            # does not change it; a value that only starts with the mask is masked: in a URL, the mask must be followed
            # by a character that ends the value there
            if (text.substr(v, MaskLen) == Mask && (v + MaskLen == len
                || (url
                    ? stops.contains(text[v + MaskLen])
                    : (MaskedValueEnds.contains(text[v + MaskLen]) || WhiteSpace.contains(text[v + MaskLen]))))) {
                i = v + MaskLen;
                continue;
            }
            int e = ConnectionUrlMasker::getValueEnd(text, v, stops);
            # a driver can take a quote or a brace literally: the text after the closing quote or brace up to the end of
            # the value is masked with it
            while (e < len && !stops.contains(text[e])) {
                ++e;
            }
            if (e > v) {
                rv += text.substr(copied, v - copied) + strmul(Fill, e - v);
                secrets += text.substr(v, e - v);
                copied = e;
            }
            i = e;
        }
        return rv + text.substr(copied);
    }

    #! Returns the offset after the value that starts at the given offset
    private:internal static int getValueEnd(string text, int v, string stops) {
        int len = text.length();
        if (ConnectionUrlMasker::isRawValue(text, v)) {
            # a raw value of a Camel endpoint (RAW(...) or RAW{...}), which can have any character, also the other
            # characters that end a value, ends as Camel ends it: at the closing parenthesis or brace that the end of
            # the text or "&" follows (or, in a text, a space or a quote); unclosed, at the end (qore#9331)
            string close = text[v + 3] == "(" ? ")" : "}";
            int e = v + 4;
            while (e < len) {
                if (text[e] == close && (e + 1 == len || RawValueStops.contains(text[e + 1]))) {
                    return e + 1;
                }
                ++e;
            }
            return len;
        }
        if (v < len && text[v] == "{") {
            # a value in braces ends at its closing brace; "}}" is a brace in the value; unclosed, at the end
            int e = v + 1;
            while (e < len) {
                if (text[e] == "}") {
                    if (e + 1 < len && text[e + 1] == "}") {
                        e += 2;
                        continue;
                    }
                    return e + 1;
                }
                ++e;
            }
            return len;
        }
        if (v < len && (text[v] == "\"" || text[v] == "'")) {
            # a quoted value, as in a JAAS configuration, ends at its closing quote, where a backslash escapes the
            # next character and a doubled quote is a quote in the value (as in SQL); unclosed, at the end
            string q = text[v];
            int e = v + 1;
            while (e < len) {
                if (text[e] == "\\") {
                    e += 2;
                    continue;
                }
                if (text[e] == q) {
                    if (e + 1 < len && text[e + 1] == q) {
                        e += 2;
                        continue;
                    }
                    return e + 1;
                }
                ++e;
            }
            return len;
        }
        # a quote does not end a value, so that an escaped quote at the start of a value (as in
        # password=\"secret\" in a quoted JAAS configuration) does not leave the value unmasked
        int e = v;
        while (e < len && !stops.contains(text[e])) {
            ++e;
        }
        return e;
    }

    #! Returns @ref True if a raw value of a Camel endpoint (\c "RAW(" or \c "RAW{", without regard to case) starts
    #! at the given offset
    private:internal static bool isRawValue(string text, int v) {
        string start = text.substr(v, 4).upr();
        return start == "RAW(" || start == "RAW{";
    }

    #! Returns @ref True if a name can start after the given character
    /** After a separator of a URL, after \c "=" and \c "#" (a value or fragment can hold a property), and, as a
        text can quote or bracket a URL or a property, after a quote, an opening bracket and \c "|"
    */
    private:internal static bool isSeparator(string c) {
        return "?&;(,:/=#\"'[{<|".contains(c) || WhiteSpace.contains(c);
    }

    #! Returns @ref True if the given character ends a name
    private:internal static bool isNameStop(string c) {
        return "=?&;(),:/@{}#\"'".contains(c) || WhiteSpace.contains(c);
    }
}
}

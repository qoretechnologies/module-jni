# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore JakartaJmsDataProvider module definition

/** JmsDataProviderBase.qc Copyright 2026 Qore Technologies, s.r.o.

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

# import Jakarta JMS classes
%module-cmd(jni) import jakarta.jms.ConnectionFactory
%module-cmd(jni) import jakarta.jms.Connection
%module-cmd(jni) import jakarta.jms.Session
%module-cmd(jni) import jakarta.jms.Destination
%module-cmd(jni) import jakarta.jms.Queue
%module-cmd(jni) import jakarta.jms.Topic
%module-cmd(jni) import jakarta.jms.Message
%module-cmd(jni) import jakarta.jms.TextMessage
%module-cmd(jni) import jakarta.jms.MapMessage
%module-cmd(jni) import jakarta.jms.BytesMessage
%module-cmd(jni) import jakarta.jms.MessageProducer
%module-cmd(jni) import jakarta.jms.MessageConsumer
%module-cmd(jni) import jakarta.jms.QueueBrowser
%module-cmd(jni) import jakarta.jms.TemporaryQueue
%module-cmd(jni) import jakarta.jms.DeliveryMode
%module-cmd(jni) import jakarta.jms.JMSException
%module-cmd(jni) import java.util.Enumeration
%module-cmd(jni) import java.util.Collections
%module-cmd(jni) import java.util.ArrayList

%try-module json >= 1.5
%define NoJson
%endtry

%try-module yaml
%define NoYaml
%endtry

#! contains all public definitions in the JakartaJmsDataProvider module
public namespace JakartaJmsDataProvider {
#! Java byte[] class reference for use with getBody() — cached to avoid repeated load_class() calls
/** The JNI bridge automatically converts Java \c byte[] return values to Qore \c binary.
    Use this with \c Message.getBody(ByteArrayClass) to extract binary message bodies.
*/
public const ByteArrayClass = load_class("[B");

#! Base class for JMS data provider classes with shared JNI imports and utility methods
/** The connection options, with the credentials of the provider's creator, are a \c private:internal member, which a
    subclass cannot read.

    Objects of this class cannot be serialized (\c SERIALIZATION-ERROR), as they hold the connection options with the
    credentials of their creator; the members that hold them are \c transient (qore#7944).

    @note The credentials are protected from code that a restricting sandbox governs.  The reflection module lets
    code that is restricted only by parse options (such as \c PO_NO_FILESYSTEM) read the internals of objects, and a
    sandbox that trusts the code with uncontrolled APIs (\c SandboxManager::setUncontrolledApiPolicy()) does so,
    too, so neither of them is a credential boundary
*/
public class JmsDataProviderBase inherits DataProvider::AbstractDataProvider {
    #! Refuses the serialization of the object (qore#7944)
    /** The object holds a connection or client authenticated with the credentials of its creator, or the options
        with them; the members that hold them are \c transient, so they are never serialized, and an object restored
        without them could not work, so serialization is refused; a data provider is created again instead

        @throw SERIALIZATION-ERROR always
    */
    private:internal *hash<auto> serializeMembers(*hash<auto> members) {
        throw "SERIALIZATION-ERROR", sprintf("a data provider of the %s module (class %y) cannot be serialized, as it "
            "holds a connection or client authenticated with the credentials of its creator; create a new data "
            "provider instead", "jakarta-jms", self.className());
    }

    private:internal {
        #! Connection options
        /** They hold the host's credentials, so subclasses, which restricted code can declare, read them only with
            getOptionsIntern() (qore#7944)
        */
        transient hash<auto> copts;
    }

    #! Creates the object from constructor options
    constructor(hash<auto> copts) {
        # Java I/O that the sandbox does not control: sandboxed code is refused (qore#5632)
        DataProviderActionCatalog::checkSandboxAccess(JakartaJmsDataProvider::AppName);
        self.copts = copts;
    }

    #! Returns the connection options for the classes of this module
    /** Only the module's own token is accepted (Priv::check_token()), so only the module's own classes can read the
        options; a subclass that other code declares cannot (qore#7944)
    */
    final private hash<auto> getOptionsIntern(Priv::CreatorOptions token) {
        Priv::check_token(token);
        return copts;
    }

    #! Returns the connection options of a data provider for the classes of this module (qore#7944)
    /** Only the module's own token is accepted (Priv::check_token()).

        No method of the object given is called: the type check of the parameter also accepts an object of a class
        that other code declares with the name and signature of this class, whose methods would receive the token;
        such an object has no member of this class, so reading the member fails
    */
    static hash<auto> getOptionsOf(JmsDataProviderBase provider, Priv::CreatorOptions token) {
        Priv::check_token(token);
        return provider.copts;
    }

    #! Sets the connection options for the classes of this module (qore#7944)
    final private setOptionsIntern(hash<auto> copts, Priv::CreatorOptions token) {
        Priv::check_token(token);
        self.copts = copts;
    }

    #! Creates a JMS ConnectionFactory from options
    /** @param copts the connection options

        @return the ConnectionFactory instance

        @note The JMS provider JARs must be on the classpath before this method is called.
        Use the \c provider_classpath option to specify JARs to add, or set the
        \c QORE_JNI_CLASSPATH environment variable, or use
        \c %%module-cmd(jni) add-classpath directives in your code.
    */
    static ConnectionFactory createConnectionFactory(hash<auto> copts) {
        return JmsDataProviderBase::createConnectionFactoryIntern(copts, True, NOTHING);
    }

    #! Creates a JMS ConnectionFactory from the options of a connection's creator (qore#7811)
    /** For the module's connections: the members and options of a connection are confined for code that the host lent
        it to (ConnectionProvider's getLentTargetSource() and getLentDataProviderSource())

        @param copts the options of the connection's creator
        @param token the module's token
        @param src the connection that the options were taken from: a class option that its creator gave it, when
        that creator may load classes, is not refused to code restricted from the \c UNCONTROLLED_API functional
        domain (JmsConnection::isCreatorClassValue(); qore#5742)
        @param creator_classpath the entries of the connection's \c provider_classpath option that its creator gave,
        which are added under the creator's sandbox policy (qore#7350)
    */
    static ConnectionFactory createConnectionFactory(hash<auto> copts, Priv::CreatorOptions token,
            *JmsConnection src, *Jni::org::qore::jni::CreatorClasspath creator_classpath) {
        # the token is checked by identity: other code can declare a class that the type check accepts (qore#7944)
        Priv::check_token(token);
        return JmsDataProviderBase::createConnectionFactoryIntern(copts, False, src, creator_classpath);
    }

    #! Creates a JMS ConnectionFactory from options
    /** @param copts the connection options
        @param check_caller if the options are the calling code's, so that a \c provider_classpath is checked
        @param src the connection that the options were taken from, if any (see JmsConnection::isCreatorClassValue())
        @param creator_classpath the provider classpath entries of a connection's creator, if the options are a
        connection's
    */
    private:internal static ConnectionFactory createConnectionFactoryIntern(hash<auto> copts, bool check_caller,
            *JmsConnection src, *Jni::org::qore::jni::CreatorClasspath creator_classpath) {
        # private:internal: a subclass, which code restricted from the file system can declare, cannot call it
        # (qore#7811)
        # both options make Java load code that the sandbox does not control: before either is used (qore#5742);
        # the connection factory class is always named, so code that may not load arbitrary classes cannot use JMS
        if (copts.provider_classpath) {
            # the sandbox first, then the file system restriction, then the parse options of the calling code
            Jni::org::qore::jni::check_class_option("jakarta-jms", "provider_classpath", NOTHING, True);
            # the classpath names local files that Java loads as code: the module's own Program would add them, so
            # the calling code's file system restriction is checked here (qore#7811)
            if (check_caller) {
                Priv::check_path_option("provider_classpath");
            }
            Jni::org::qore::jni::check_class_option("jakarta-jms", "provider_classpath", NOTHING,
                JmsConnection::isCreatorClassValue(src, "provider_classpath", copts.provider_classpath));
        }
        Jni::org::qore::jni::check_class_option("jakarta-jms", "connection_factory_class", NOTHING,
            JmsConnection::isCreatorClassValue(src, "connection_factory_class", copts.connection_factory_class));
        # the parameters of a broker URL can name classes, configuration and deserialization rules that the JMS
        # provider loads; the URL syntax differs from provider to provider, so any URL is checked (qore#5742)
        if (exists copts.url) {
            Jni::org::qore::jni::check_class_option("jakarta-jms", "url", "is a broker URL, whose parameters can "
                "name Java classes or configuration for the JMS provider to load",
                JmsConnection::isCreatorClassUrlValue(src, copts.url));
        }

        # the provider classpath entries as they are added
        list<string> paths = ();
        if (copts.provider_classpath) {
            foreach string path in (copts.provider_classpath.split(",")) {
                path = trim(path);
                if (path.val()) {
                    paths += path;
                }
            }
        }
        # the administrator's strict provider allowlist, if it is enabled, for every caller, trusted code included:
        # before anything is added or loaded (qore#5742)
        map Jni::org::qore::jni::check_provider_classpath("jakarta-jms", "provider_classpath", $1), paths;
        if (exists copts.connection_factory_class) {
            Jni::org::qore::jni::check_provider_class("jakarta-jms", "connection_factory_class",
                copts.connection_factory_class);
        }

        # load provider JARs at runtime if specified: they are added to the class loader of the module's own Program,
        # which every Program that uses the module shares; the command checks each entry against a filesystem policy
        # and binds that policy to it (a grant if no sandbox policy restricts the filesystem), and the connection
        # factory class is looked up there under the policies of the code that added each entry, not of the calling
        # code (qore#7350).  An entry of the connection's creator is its grant, checked against the policy of the code
        # that created the connection, also for a borrower that the host lent it to, as the jdbc driver judges its
        # classpath option by the code that set it; any other entry is checked against the policy of the calling code
        foreach string path in (paths) {
            if (creator_classpath && creator_classpath.covers(path)) {
                creator_classpath.add(path);
            } else {
                Program::issueModuleCmd("jni", "add-classpath " + path);
            }
        }

        # load the connection factory class
        lang::Class factory_cls = load_class(copts.connection_factory_class);

        # try single-arg String constructor with URL (works for Artemis, TIBCO, etc.)
        try {
            auto factory = factory_cls.getConstructor(load_class("java/lang/String"))
                .newInstance(copts.url);
            return cast<ConnectionFactory>(factory);
        } catch () {
            # fall through to no-arg constructor
        }

        # try no-arg constructor + setter
        auto factory = factory_cls.getConstructor().newInstance();

        # try common setter methods
        list<string> setter_methods = ("setBrokerURL", "setServerUrl", "setBrokerUri",
            "setHostName", "setConnectionString");
        bool url_set;
        foreach string method_name in (setter_methods) {
            try {
                factory_cls.getMethod(method_name, load_class("java/lang/String"))
                    .invoke(factory, copts.url);
                url_set = True;
                break;
            } catch () {
                # try next method
            }
        }
        if (!url_set) {
            throw "JMS-CONNECTION-ERROR", sprintf("cannot set URL on connection factory class %y; "
                "tried constructors and setter methods: %y", copts.connection_factory_class,
                setter_methods);
        }
        return cast<ConnectionFactory>(factory);
    }

    #! Creates a JMS Connection from a ConnectionFactory
    /** @param factory the ConnectionFactory
        @param copts the connection options

        @return the JMS Connection
        @throw JMS-CONNECTION-ERROR if the connection factory returns no connection
    */
    static Connection createJmsConnection(ConnectionFactory factory, hash<auto> copts) {
        # the broker client's error can name the URL: it is given with its credentials masked (qore#9296); a client
        # can connect when the client ID is set
        return Priv::ConnectionUrlMasker::call(auto sub () {
            *Connection conn = copts.username.val()
                ? factory.createConnection(copts.username, copts.password)
                : factory.createConnection();
            if (!conn) {
                throw "JMS-CONNECTION-ERROR",
                    "the JMS connection factory returned no connection";
            }
            if (copts.client_id.val()) {
                conn.setClientID(copts.client_id);
            }
            return conn;
        }, copts.url);
    }

    #! Parses a destination string into a Destination object
    /** @param session the JMS Session
        @param dest_str destination string in format "queue://name" or "topic://name"

        @return the Destination object
    */
    static Destination parseDestination(Session session, string dest_str) {
        if (dest_str =~ /^queue:\/\//) {
            string name = dest_str;
            name =~ s/^queue:\/\///;
            return session.createQueue(name);
        }
        if (dest_str =~ /^topic:\/\//) {
            string name = dest_str;
            name =~ s/^topic:\/\///;
            return session.createTopic(name);
        }
        # default: treat as queue name
        return session.createQueue(dest_str);
    }

    #! Returns the session acknowledge mode integer from option string
    static int getSessionMode(string mode) {
        switch (mode) {
            case "AUTO_ACKNOWLEDGE": return Session::AUTO_ACKNOWLEDGE;
            case "CLIENT_ACKNOWLEDGE": return Session::CLIENT_ACKNOWLEDGE;
            case "DUPS_OK_ACKNOWLEDGE": return Session::DUPS_OK_ACKNOWLEDGE;
            case "SESSION_TRANSACTED": return Session::SESSION_TRANSACTED;
        }
        throw "JMS-SESSION-ERROR", sprintf("unknown session mode %y; valid modes: AUTO_ACKNOWLEDGE, "
            "CLIENT_ACKNOWLEDGE, DUPS_OK_ACKNOWLEDGE, SESSION_TRANSACTED", mode);
    }
}
}

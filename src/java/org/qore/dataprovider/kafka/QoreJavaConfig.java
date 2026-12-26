package org.qore.dataprovider.kafka;

import java.util.Properties;
import java.util.HashMap;
import java.net.InetAddress;
import java.net.UnknownHostException;
import java.util.Map;
import java.util.Map.Entry;
import java.util.List;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

import org.apache.kafka.clients.CommonClientConfigs;
import org.apache.kafka.common.config.ConfigDef;
import org.apache.kafka.common.config.ConfigException;

import org.qore.jni.Hash;

class QoreJavaConfig {
    /** the required config type
     */
    enum ConfType {
        SHORT,
        INT,
        FLOAT,
    }

    /** A server as "host:port" or "protocol://host:port": the host is a name, which can be empty, an IPv4 address or an
        IPv6 address (group 1), which can have a zone; it can be in brackets; the port is a number from 0 to 65535
     */
    private static final Pattern SERVER_RE = Pattern.compile("(?:[0-9a-zA-Z\\-._]*://)?"
        + "\\[?(?:[0-9a-zA-Z\\-._]*|([0-9a-fA-F.]*:[0-9a-fA-F:.]*)(?:%[0-9a-zA-Z\\-%._:]*)?)\\]?:"
        + "0*(?:[0-9]{1,4}|[1-5][0-9]{4}|6[0-4][0-9]{3}|65[0-4][0-9]{2}|655[0-2][0-9]|6553[0-5])");

    /** @param config the input configuration
        @param prop_types the types of the actual configuration names after the prefix has been stripped

        @return the properties set from config items d

        @throws ConfigException a server is not in the form "host:port" or "protocol://host:port"
     */
    public static Hash get(Hash config, Map<String, ConfType> prop_types) throws Throwable {
        Hash props = new Hash();

        for (Entry<String, Object> entry : config.entrySet()) {
            Object val = entry.getValue();
            if (val == null) {
                continue;
            }
            String key = entry.getKey();
            // convert value if necessary
            if (prop_types != null && prop_types.containsKey(key)) {
                val = convertValue(config, key, prop_types.get(key));
            }
            props.put(key, val);
            //System.out.printf("setting %s = %s\n", key, val.toString());
        }

        checkServers(props.get(CommonClientConfigs.BOOTSTRAP_SERVERS_CONFIG));
        return props;
    }

    /** Refuses a server with anything else than a protocol before the host, such as a user name and a password, and one
        whose host is neither a name nor an address.

        The Kafka client ignores such text since version 3.9.2 and connects to the host; earlier versions refused it.

        @param servers a comma-separated string or a list of servers, or null
     */
    private static void checkServers(Object servers) {
        // the client reads the option in the same way
        Object list = ConfigDef.parseType(CommonClientConfigs.BOOTSTRAP_SERVERS_CONFIG, servers, ConfigDef.Type.LIST);
        if (list == null) {
            return;
        }
        int pos = 0;
        for (Object server : (List<?>)list) {
            ++pos;
            // the client ignores empty strings, and refuses other types itself
            if (!(server instanceof String) || ((String)server).isEmpty()) {
                continue;
            }
            if (!isServer((String)server)) {
                // the text can be a part of a password, so it is not in the error
                throw new ConfigException("Invalid url in " + CommonClientConfigs.BOOTSTRAP_SERVERS_CONFIG
                    + ": server " + pos + " is not in the form host:port");
            }
        }
    }

    /** Returns true if the text is a server in the form "host:port" or "protocol://host:port"

        KafkaDataProviderBase::isValidServer() has the same rule.
     */
    private static boolean isServer(String server) {
        Matcher m = SERVER_RE.matcher(server);
        return m.matches() && (m.group(1) == null || isIpv6Address(m.group(1)));
    }

    /** Returns true if the text, which has at least one ":", is an IPv6 address without a zone
     */
    private static boolean isIpv6Address(String host) {
        try {
            // in brackets, the text is only read as an address
            InetAddress.getByName("[" + host + "]");
            return true;
        } catch (UnknownHostException e) {
            return false;
        }
    }

    /** converts values to the required type
     */
    private static Object convertValue(Hash config, String key, ConfType type) {
        switch (type) {
            case SHORT:
                return config.getAsShort(key);

            case INT:
                return config.getAsInt(key);

            case FLOAT:
                return config.getAsFloat(key);
            }

        return null;
    }
}

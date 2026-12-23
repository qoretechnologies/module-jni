package org.qore.dataprovider.kafka;

import java.util.Properties;
import java.util.HashMap;
import java.util.Map;
import java.util.Map.Entry;
import java.util.List;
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

    /** A server as "host:port" or "protocol://host:port"; an IPv6 address can be in brackets
     */
    private static final Pattern SERVER_RE =
        Pattern.compile("(?:[0-9a-zA-Z\\-%._]*://)?\\[?[0-9a-zA-Z\\-%._:]*\\]?:[0-9]+");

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

    /** Refuses a server with anything else than a protocol before the host, such as a user name and a password.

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
            if (server instanceof String && !((String)server).isEmpty()
                    && !SERVER_RE.matcher((String)server).matches()) {
                // the text can be a part of a password, so it is not in the error
                throw new ConfigException("Invalid url in " + CommonClientConfigs.BOOTSTRAP_SERVERS_CONFIG
                    + ": server " + pos + " cannot be used; give each server as host:port");
            }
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

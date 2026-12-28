/*  OpcUaNodeId.java Copyright 2026 Qore Technologies, s.r.o.

    Permission is hereby granted, free of charge, to any person obtaining a copy of this software and
    associated documentation files (the "Software"), to deal in the Software without restriction. THE
    SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND.
*/

package org.qore.opcua.addressspace;

import java.util.Base64;
import java.util.HexFormat;
import java.util.UUID;

/**
 * An OPC UA NodeId in its text form ({@code ns=1;s=Temperature}, {@code i=11}).
 *
 * <p>The same texts are accepted, and the same canonical text is given, as with the NodeId class of Eclipse Milo;
 * the parser has a class of its own so that no class of a client library can be reached from it.
 */
final class OpcUaNodeId {
    /** Standard nodes that the NodeSet2 export refers to. */
    static final String HAS_TYPE_DEFINITION = "i=40";
    static final String FOLDER_TYPE = "i=61";
    static final String OBJECTS_FOLDER = "i=85";
    static final String ORGANIZES = "i=35";
    static final String HAS_PROPERTY = "i=46";
    static final String HAS_COMPONENT = "i=47";
    static final String ARGUMENT = "i=296";
    static final String ARGUMENT_ENCODING_DEFAULT_XML = "i=297";

    private static final int MAX_NAMESPACE_INDEX = 65535;
    private static final long MAX_NUMERIC_IDENTIFIER = 0xFFFFFFFFL;

    private final int namespaceIndex;

    /** The type and the identifier in canonical form (e.g. {@code i=11}). */
    private final String text;

    /** The identifier alone, as text. */
    private final String identifier;

    private OpcUaNodeId(int namespaceIndex, String text, String identifier) {
        if (namespaceIndex < 0 || namespaceIndex > MAX_NAMESPACE_INDEX) {
            throw new IllegalArgumentException("invalid namespace index " + namespaceIndex);
        }
        this.namespaceIndex = namespaceIndex;
        this.text = text;
        this.identifier = identifier;
    }

    /** Returns the NodeId with a string identifier. */
    static OpcUaNodeId ofString(int namespaceIndex, String identifier) {
        return new OpcUaNodeId(namespaceIndex, "s=" + identifier, identifier);
    }

    /**
     * Parses the text form of a NodeId.
     *
     * @throws IllegalArgumentException if the text is not a NodeId
     */
    static OpcUaNodeId parse(String value) {
        int namespaceIndex = 0;
        String id = value;
        if (value.startsWith("ns=")) {
            int semicolon = value.indexOf(';');
            if (semicolon < 0) {
                throw new IllegalArgumentException("a NodeId with a namespace index requires an identifier");
            }
            // NumberFormatException is an IllegalArgumentException
            namespaceIndex = Integer.parseInt(value.substring(3, semicolon));
            id = value.substring(semicolon + 1);
        }
        if (id.length() < 2) {
            throw new IllegalArgumentException("a NodeId requires an identifier type");
        }
        String rest = id.substring(2);
        switch (id.substring(0, 2)) {
            case "i=": {
                long number = Long.parseLong(rest);
                if (number < 0 || number > MAX_NUMERIC_IDENTIFIER) {
                    throw new IllegalArgumentException("a numeric identifier has at most 32 bits");
                }
                String decimal = Long.toString(number);
                return new OpcUaNodeId(namespaceIndex, "i=" + decimal, decimal);
            }
            case "s=":
                return ofString(namespaceIndex, rest);
            case "g=": {
                String guid = UUID.fromString(rest).toString();
                return new OpcUaNodeId(namespaceIndex, "g=" + guid.toUpperCase(java.util.Locale.ROOT), guid);
            }
            case "b=": {
                byte[] bytes = Base64.getDecoder().decode(rest);
                return new OpcUaNodeId(namespaceIndex, "b=" + Base64.getEncoder().encodeToString(bytes),
                    "ByteString[bytes=" + HexFormat.of().formatHex(bytes) + "]");
            }
            default:
                throw new IllegalArgumentException("unknown NodeId identifier type");
        }
    }

    int getNamespaceIndex() {
        return namespaceIndex;
    }

    String getIdentifier() {
        return identifier;
    }

    /** Returns the canonical text form; namespace index 0 is left out. */
    String toParseableString() {
        return namespaceIndex != 0 ? "ns=" + namespaceIndex + ";" + text : text;
    }
}

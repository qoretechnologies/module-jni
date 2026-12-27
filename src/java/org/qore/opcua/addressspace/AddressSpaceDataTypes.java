/*  AddressSpaceDataTypes.java Copyright 2026 Qore Technologies, s.r.o.

    Permission is hereby granted, free of charge, to any person obtaining a copy of this software and
    associated documentation files (the "Software"), to deal in the Software without restriction. THE
    SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND.
*/

package org.qore.opcua.addressspace;

import java.util.HashMap;
import java.util.Map;

/**
 * Resolves and canonicalizes the {@code data_type} of an address-space endpoint or method argument, given as text.
 *
 * <p>The canonical form of a built-in OPC UA type is its name ({@code Double}); the canonical form of any other type
 * is its parseable NodeId ({@code i=887}, {@code ns=1;i=31}).  Both spellings of a built-in type are accepted
 * wherever a data type is read, so documents written either way stay valid.
 */
public final class AddressSpaceDataTypes {
    /** The built-in types by their NodeId number, which starts at 1, with their address-space browse names. */
    private static final String[] BUILTIN_TYPES = {
        "Boolean", "SByte", "Byte", "Int16", "UInt16", "Int32", "UInt32", "Int64", "UInt64", "Float", "Double",
        "String", "DateTime", "Guid", "ByteString", "XmlElement", "NodeId", "ExpandedNodeId", "StatusCode",
        "QualifiedName", "LocalizedText", "Structure", "DataValue", "BaseDataType", "DiagnosticInfo",
    };

    /** Every accepted built-in type name mapped to its NodeId. */
    private static final Map<String, String> NAME_TO_NODE_ID = new HashMap<>();

    /** Each built-in type's NodeId mapped to its canonical name. */
    private static final Map<String, String> NODE_ID_TO_NAME = new HashMap<>();

    static {
        for (int i = 0; i < BUILTIN_TYPES.length; ++i) {
            String nodeId = "i=" + (i + 1);
            NAME_TO_NODE_ID.put(BUILTIN_TYPES[i], nodeId);
            NODE_ID_TO_NAME.put(nodeId, BUILTIN_TYPES[i]);
        }
        // the names that the encodings use for two of the types
        NAME_TO_NODE_ID.put("ExtensionObject", "i=22");
        NAME_TO_NODE_ID.put("Variant", "i=24");
    }

    private AddressSpaceDataTypes() {
    }

    /**
     * Resolves a data type written as a built-in type name or as a NodeId.
     *
     * @param dataType the data type as written in the document
     * @return the data type's NodeId in canonical text form
     * @throws IllegalArgumentException if the value is null, empty, or neither a built-in type name nor a parseable
     *     NodeId
     */
    public static String toNodeId(String dataType) {
        String trimmed = dataType != null ? dataType.trim() : "";
        if (trimmed.isEmpty()) {
            throw new IllegalArgumentException("a data type is required");
        }
        String builtin = NAME_TO_NODE_ID.get(trimmed);
        return builtin != null ? builtin : OpcUaNodeId.parse(trimmed).toParseableString();
    }

    /**
     * Returns the canonical form of a data type written as a built-in type name or as a NodeId.
     *
     * @param dataType the data type as written in the document, which may be null
     * @return the built-in type name for a built-in type, the parseable NodeId for any other resolvable type, and
     *     the value unchanged when it resolves to neither, so that validation reports it
     */
    public static String canonical(String dataType) {
        if (dataType == null) {
            return null;
        }
        String nodeId;
        try {
            nodeId = toNodeId(dataType);
        } catch (IllegalArgumentException e) {
            return dataType;
        }
        return NODE_ID_TO_NAME.getOrDefault(nodeId, nodeId);
    }
}

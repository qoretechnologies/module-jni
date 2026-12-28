/*  DataTypeNames.java Copyright 2026 Qore Technologies, s.r.o.

    Canonical OPC UA data type values for address-space documents.

    An OPC UA data type is a NodeId, but every built-in type also has a well-known name that address
    spaces, NodeSet2 aliases, and write hints are written with.  A document that reports "Double" for a
    hand-authored node and "i=11" for the same type imported from a model describes one type in two
    ways, so a consumer comparing the two sees different types; this class defines the single form the
    document carries and accepts either spelling on the way in.

    Permission is hereby granted, free of charge, to any person obtaining a copy of this software and
    associated documentation files (the "Software"), to deal in the Software without restriction. THE
    SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND.
*/

package org.qore.dataprovider.opcua;

import org.eclipse.milo.opcua.stack.core.types.builtin.NodeId;
import org.qore.opcua.addressspace.AddressSpaceDataTypes;

/**
 * Resolves and canonicalizes the {@code data_type} of an address-space endpoint or method argument.
 *
 * <p>The canonical form of a built-in OPC UA type is its name ({@code Double}); the canonical form of
 * any other type is its parseable NodeId ({@code i=887}, {@code ns=1;i=31}).  Both spellings of a
 * built-in type are accepted wherever a data type is read, so documents written either way stay valid.
 */
public final class DataTypeNames {
    private DataTypeNames() {
    }

    /**
     * Resolves a data type written as a built-in type name or as a NodeId.
     *
     * @param dataType the data type as written in the document
     * @return the data type's NodeId
     * @throws IllegalArgumentException if the value is null, empty, or neither a built-in type name nor
     *     a parseable NodeId
     */
    public static NodeId toNodeId(String dataType) {
        return NodeId.parse(AddressSpaceDataTypes.toNodeId(dataType));
    }

    /**
     * Returns the canonical form of a resolved data type.
     *
     * @param dataType the data type's NodeId, which may be null
     * @return the built-in type name for a built-in type, otherwise the parseable NodeId
     */
    public static String canonical(NodeId dataType) {
        return dataType != null ? AddressSpaceDataTypes.canonical(dataType.toParseableString()) : null;
    }

    /**
     * Returns the built-in scalar type name the value codec builds values for.
     *
     * @param dataType the data type's NodeId, which may be null
     * @return the scalar type name, or null when the type is not one the codec builds
     */
    public static String scalarName(NodeId dataType) {
        String name = canonical(dataType);
        return name != null && ValueCodec.isSupportedScalarType(name) ? name : null;
    }
}

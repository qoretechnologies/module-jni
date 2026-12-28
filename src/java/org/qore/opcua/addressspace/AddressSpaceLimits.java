/*  AddressSpaceLimits.java Copyright 2026 Qore Technologies, s.r.o.

    Permission is hereby granted, free of charge, to any person obtaining a copy of this software and
    associated documentation files (the "Software"), to deal in the Software without restriction. THE
    SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND.
*/

package org.qore.opcua.addressspace;

import java.util.Map;

/**
 * The limits of an operation on an address space; an operation ends with an error before it uses more.
 *
 * <p>The parser runs in the Java heap, which the memory limit of a Qore sandbox does not cover, so the parser has
 * limits of its own.
 */
public final class AddressSpaceLimits {
    /** The most characters of a text that is read or written. */
    final int maxText;

    /** The most nodes of an address space. */
    final int maxNodes;

    /** The most XML elements of a NodeSet2 document. */
    final int maxElements;

    /** The most levels of nested XML elements and of nested nodes. */
    final int maxDepth;

    /** The characters of the texts that the operation has repeated or put together so far. */
    private long text;

    /** The XML elements and the values in lists of their attributes so far. */
    private long elements;

    private AddressSpaceLimits(int maxText, int maxNodes, int maxElements, int maxDepth) {
        this.maxText = maxText;
        this.maxNodes = maxNodes;
        this.maxElements = maxElements;
        this.maxDepth = maxDepth;
    }

    /** Returns no limits: for a runtime server, whose address space is given by the code that owns it. */
    static AddressSpaceLimits none() {
        return new AddressSpaceLimits(Integer.MAX_VALUE, Integer.MAX_VALUE, Integer.MAX_VALUE, Integer.MAX_VALUE);
    }

    /** Returns the limits given as {@code max_text}, {@code max_nodes}, {@code max_elements} and {@code max_depth}. */
    static AddressSpaceLimits of(Map<String, Object> limits) {
        return new AddressSpaceLimits(get(limits, "max_text"), get(limits, "max_nodes"),
            get(limits, "max_elements"), get(limits, "max_depth"));
    }

    private static int get(Map<String, Object> limits, String key) {
        Object value = limits.get(key);
        if (!(value instanceof Number) || ((Number) value).longValue() < 1
                || ((Number) value).longValue() > Integer.MAX_VALUE) {
            throw new IllegalArgumentException("invalid limit `" + key + "`");
        }
        return ((Number) value).intValue();
    }

    void checkText(long size) {
        check(size, maxText, "max_text", "characters of text");
    }

    /**
     * Counts a text before it is repeated or put together.
     *
     * <p>A namespace URI, an alias or the name of a containing node is written once in a document and repeated for
     * every node that refers to it, so the size of the document does not limit the size of the result.
     */
    void addText(long size) {
        text += size;
        if (maxText != Integer.MAX_VALUE) {
            checkText(text);
        }
    }

    void checkNodes(long count) {
        check(count, maxNodes, "max_nodes", "nodes");
    }

    /** Counts XML elements, or the values of a list in an attribute before the list is made. */
    void addElements(long count) {
        elements += count;
        check(elements, maxElements, "max_elements", "XML elements and list values");
    }

    void checkDepth(long depth) {
        check(depth, maxDepth, "max_depth", "nested levels");
    }

    private static void check(long value, int limit, String name, String what) {
        if (value > limit) {
            throw new AddressSpaceSchema.SchemaException("/", null, "the address space exceeds the limit `" + name
                + "` of " + limit + " " + what);
        }
    }
}

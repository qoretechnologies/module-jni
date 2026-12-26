/*  OpcUaEndpointSelector.java Copyright 2026 Qore Technologies, s.r.o.

    Permission is hereby granted, free of charge, to any person obtaining a copy of this software and
    associated documentation files (the "Software"), to deal in the Software without restriction.
    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND.
*/

package org.qore.dataprovider.opcua;

import java.security.GeneralSecurityException;
import java.security.Signature;
import java.util.List;
import java.util.Optional;
import java.util.function.Function;
import java.util.stream.Collectors;
import javax.crypto.Cipher;

import org.eclipse.milo.opcua.stack.core.StatusCodes;
import org.eclipse.milo.opcua.stack.core.UaRuntimeException;
import org.eclipse.milo.opcua.stack.core.security.SecurityPolicy;
import org.eclipse.milo.opcua.stack.core.transport.TransportProfile;
import org.eclipse.milo.opcua.stack.core.types.enumerated.MessageSecurityMode;
import org.eclipse.milo.opcua.stack.core.types.structured.EndpointDescription;

/** Endpoint selector helpers for Milo clients.

    <p>An endpoint is selected only if it has the security that was asked for: no other endpoint is taken instead, as
    the client would then connect with less protection than its configuration demands.</p>
*/
public final class OpcUaEndpointSelector {
    // the policies that are used when none is asked for, the strongest first; "None" and the deprecated policies are
    // used only when they are asked for
    private static final List<SecurityPolicy> PREFERRED = List.of(SecurityPolicy.Aes256_Sha256_RsaPss,
        SecurityPolicy.Aes128_Sha256_RsaOaep, SecurityPolicy.Basic256Sha256);

    private OpcUaEndpointSelector() {
    }

    /**
     * Returns an endpoint selector for the given security policy and message security mode.
     *
     * @param securityPolicyName Milo {@link SecurityPolicy} enum name; empty/null means the strongest policy that the
     * server offers and this Java runtime supports, never {@code None}
     * @param securityModeName {@link MessageSecurityMode} enum name; empty/null means {@code SignAndEncrypt}; ignored
     * with the policy {@code None}, which has no other mode than {@code None}
     * @return selector returning the first endpoint with this security; it throws a {@link UaRuntimeException} that
     * names the security that the server offers if there is no such endpoint
     */
    public static Function<List<EndpointDescription>, Optional<EndpointDescription>>
            forSecurity(String securityPolicyName, String securityModeName) {
        List<SecurityPolicy> policies = isEmpty(securityPolicyName)
            ? PREFERRED : List.of(SecurityPolicy.valueOf(securityPolicyName));
        MessageSecurityMode mode = policies.contains(SecurityPolicy.None) ? MessageSecurityMode.None
            : isEmpty(securityModeName) ? MessageSecurityMode.SignAndEncrypt
            : MessageSecurityMode.valueOf(securityModeName);
        if (mode == MessageSecurityMode.Invalid
                || (mode == MessageSecurityMode.None && !policies.contains(SecurityPolicy.None))) {
            throw new IllegalArgumentException("message security mode " + mode
                + " cannot be used with a security policy other than None");
        }

        return endpoints -> {
            List<EndpointDescription> usable = endpoints == null ? List.of() : endpoints.stream()
                .filter(e -> TransportProfile.TCP_UASC_UABINARY.getUri().equals(e.getTransportProfileUri()))
                .collect(Collectors.toList());
            for (SecurityPolicy policy : policies) {
                for (EndpointDescription endpoint : usable) {
                    if (policy.getUri().equals(endpoint.getSecurityPolicyUri())
                            && mode == endpoint.getSecurityMode()) {
                        String missing = getMissingAlgorithm(policy);
                        if (missing != null && isEmpty(securityPolicyName)) {
                            break;
                        }
                        if (missing != null) {
                            throw new UaRuntimeException(StatusCodes.Bad_SecurityPolicyRejected, "the security policy "
                                + policy + " needs the algorithm " + missing + ", which no security provider of this "
                                + "Java runtime has; no other policy is used unless the option \"security_policy\" "
                                + "names it");
                        }
                        return Optional.of(endpoint);
                    }
                }
            }
            String offered = usable.stream().map(OpcUaEndpointSelector::describe).distinct()
                .collect(Collectors.joining(", "));
            throw new UaRuntimeException(StatusCodes.Bad_SecurityPolicyRejected, "the server offers no endpoint with "
                + (isEmpty(securityPolicyName) ? "a security policy of the client" : "the security policy "
                    + securityPolicyName)
                + " and the message security mode " + mode + "; it offers: "
                + (offered.isEmpty() ? "no opc.tcp endpoint" : offered)
                + "; no other endpoint is used unless the options \"security_policy\" and \"message_security_mode\" "
                + "name it");
        };
    }

    /** Returns the name of an algorithm of the policy that this Java does not have, or null if it has them all.

        The names are the ones that Milo asks for. The Java runtime has no provider for those of
        {@code Aes256_Sha256_RsaPss} unless the process adds one, such as Bouncy Castle.
    */
    private static String getMissingAlgorithm(SecurityPolicy policy) {
        if (policy == SecurityPolicy.None) {
            return null;
        }
        String name = policy.getAsymmetricSignatureAlgorithm().getTransformation();
        try {
            Signature.getInstance(name);
            name = policy.getAsymmetricEncryptionAlgorithm().getTransformation();
            Cipher.getInstance(name);
            return null;
        } catch (GeneralSecurityException e) {
            return name;
        }
    }

    private static boolean isEmpty(String str) {
        return str == null || str.isEmpty();
    }

    private static String describe(EndpointDescription endpoint) {
        String uri = String.valueOf(endpoint.getSecurityPolicyUri());
        // the last part of the URI is the name of the policy; the text comes from the server, so it is shortened
        String name = uri.substring(uri.lastIndexOf('#') + 1).replaceAll("[^A-Za-z0-9_.-]", "?");
        return name.substring(0, Math.min(name.length(), 40)) + "/" + endpoint.getSecurityMode();
    }
}

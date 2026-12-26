// Copyright (C) 2026 Qore Technologies, s.r.o.
// SPDX-License-Identifier: MIT

import java.util.List;
import java.util.Map;
import java.util.Set;
import javax.security.auth.callback.Callback;
import javax.security.auth.callback.UnsupportedCallbackException;
import javax.security.auth.login.AppConfigurationEntry;

import org.apache.kafka.common.security.auth.AuthenticateCallbackHandler;
import org.apache.kafka.common.security.oauthbearer.OAuthBearerToken;
import org.apache.kafka.common.security.oauthbearer.OAuthBearerTokenCallback;

/** A login callback handler that gives the token for the login itself
 */
public class KafkaTestLoginHandler implements AuthenticateCallbackHandler {
    /** The token "token" of the user "user"
     */
    public static class Token implements OAuthBearerToken {
        private final long end = System.currentTimeMillis() + 3600000;

        @Override
        public String value() {
            return "token";
        }

        @Override
        public Set<String> scope() {
            return Set.of();
        }

        @Override
        public long lifetimeMs() {
            return end;
        }

        @Override
        public String principalName() {
            return "user";
        }

        @Override
        public Long startTimeMs() {
            return null;
        }
    }

    @Override
    public void configure(Map<String, ?> configs, String mechanism, List<AppConfigurationEntry> entries) {
    }

    @Override
    public void handle(Callback[] callbacks) throws UnsupportedCallbackException {
        for (Callback c : callbacks) {
            if (!(c instanceof OAuthBearerTokenCallback)) {
                throw new UnsupportedCallbackException(c);
            }
            ((OAuthBearerTokenCallback)c).token(new Token());
        }
    }

    @Override
    public void close() {
    }
}

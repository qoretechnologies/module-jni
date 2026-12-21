# Patched Eclipse Paho MQTTv5 client

`qlib/MqttDataProvider/jar/org.eclipse.paho.mqttv5.client-1.2.5-qore1.jar` is a modified version of the Eclipse Paho
MQTTv5 client 1.2.5 (`org.eclipse.paho:org.eclipse.paho.mqttv5.client:1.2.5`). The MqttDataProvider module bundles
it instead of the release jar.

## The problems

1. In Paho 1.2.5, `CommsCallback.start()` starts a callback thread only when the state of the earlier one is
   `STOPPED`; otherwise it waits in `while (!isRunning())` until a thread runs. When the connection is lost (or a
   connect is aborted with a forced disconnect) while the callback thread is still in a callback, the shutdown only
   flags the thread to stop. A connect that starts before the callback returns then finds the thread still running,
   starts none, and waits forever: nothing sets the target state back to `RUNNING`.

   The main case is a message or connected handler that sends a message after the connection was lost while it ran.
   The send connects the client from the callback thread, and Paho's connect thread then waits for that thread to
   stop, while the handler waits for the connect.

2. `ClientComms.ConnectBG.start()` creates the connect thread with `new Thread(this)`, and `run()` names it
   `MQTT Con: <client id>` only when it runs. The module finds the connect threads of a client by that name, to keep
   from starting a connect while one of an aborted connect is still alive (a forced disconnect does not stop it); a
   thread that Paho created but that did not run yet was missed.

3. With the fix for problem 1, a callback of an earlier connection can return after the next connection started. An
   acknowledgment that it makes then (a manual `messageArrivedComplete()`, or Paho's automatic QoS 1 PUBACK after
   `messageArrived()` returns) must not go out on the new connection, where the message ID can name another message.

4. In Paho 1.2.5, an acknowledgment that is made while the client is disconnected (after `ClientState.disconnected()`
   cleared the pending flows, and before the next connection's CONNACK) is queued, and stops the next connect:
   `ClientState.get()` returns `null` while the client is not connected and the first pending flow is not a CONNECT,
   so the next connection's `CommsSender` ends before it reports that it runs, and `CommsSender.start()` waits
   forever in `while (!isRunning())` on the connect thread (`MQTT Con: <client id>`); the CONNECT is never sent.
   This happens when a handler returns after the connection was lost and before the next connect starts, both
   with manual acknowledgments and with Paho's automatic QoS 1 PUBACK (qore#9471, qore#9551).

No Paho release has a fix. 1.2.5 is the latest release, and upstream `master` (commit 9c742c1d, 2024-01-19) has the
same `CommsCallback.start()` and `ConnectBG.start()`.

## The patch

`paho-1.2.5-qore.patch` changes `CommsCallback.java`, `ClientState.java` and `ClientComms.java`:

- Each `CommsCallback.start()` increments a generation. A callback thread runs only while its own generation is the
  current one.
- `start()` also starts a new thread when the earlier one is only finishing (its target state is `STOPPED`). It does
  not wait for the earlier thread, so a connect made on that thread works.
- The earlier thread ends after its current callback, without ever processing the new connection's queues:
  - it checks its generation with the queue lock held before it takes an item, and `start()` clears the queues with
    that lock held after it ended the earlier generation;
  - it does not change the new thread's state (`current_state`, `callbackThread`), or the quiesce state;
  - it does not shut the new connection down if its callback throws.
- The earlier thread's callback still runs while the new thread runs the new connection's callbacks: the client's
  callbacks can run on two threads at the same time until the earlier callback returns.
- A message is acknowledged only on its own connection. Each callback thread records its generation (a thread
  local), and an acknowledgment made on a callback thread (the automatic QoS 1 PUBACK, or a manual
  `messageArrivedComplete()` for QoS 1 or 2) checks that the thread's generation is still the current one, and
  queues the acknowledgment, with a lock held that `start()` also holds while it increments the generation; a stale
  acknowledgment is not sent (logged at `FINE`). The next connection's `start()` comes before its CONNECT is sent,
  so an acknowledgment made on the callback thread of an earlier connection is never queued once the next
  connection can be connected. The check is not made for a `messageArrivedComplete()` call on another thread,
  which acknowledges on the current connection as upstream does. The lock is held for no wait (an acknowledgment
  is only queued), and is taken with no other lock held.
- An acknowledgment that the callback makes, Paho's automatic QoS 1 PUBACK when `messageArrived()` returns
  (`CommsCallback.handleMessage()`) or a manual one (`messageArrivedComplete()`, on any thread), is queued only
  while the client is connected (`ClientState.sendAckIfConnected()`); otherwise it is not sent (logged at `FINE`).
  The check and the queueing are made with the queue lock held, and `ClientState.disconnected()` clears the
  connected flag with that lock held before it clears the pending flows, so an acknowledgment is either queued
  before the pending flows of its connection are cleared, or not queued at all: it never stops the next connect
  (problem 4). Together with the generation check, an acknowledgment of a message of an earlier connection is never
  sent on a later one. Upstream would not send an acknowledgment queued while disconnected either: the next CONNACK
  replaces the pending flows (`ClientState.restoreInflightMessages()`). A QoS 1 message that is not acknowledged
  so is sent again by the server when the client connects again with its session, as MQTT requires for a QoS 1
  message without its PUBACK; with a clean start, or after the session expired, it is lost, as any QoS 1 message
  whose PUBACK the server did not receive before the connection was lost.
- `start()` no longer takes the queue lock with the lifecycle lock held, as an earlier thread can hold the queue lock
  while it reads its state.
- A `stop()` between `start()` and the moment the new thread runs stops that thread as well (it ends as soon as it
  runs), and `start()` then returns instead of waiting for a running thread. Paho 1.2.5 ignored such a `stop()`,
  which left a callback thread running.
- `ConnectBG.start()` creates the connect thread with its name (`new Thread(this, threadName)`), so it can be found
  by its name as soon as it exists. With an executor service, the thread is still named when the task runs.

### Remaining behavior

`CommsSender.start()` still waits without a bound for a sender thread to report that it runs, as in Paho 1.2.5: a
flow other than CONNECT queued while the client is disconnected still stops the next connect. The patch removes
the queueing of the acknowledgments that the callback makes while disconnected; it does not bound that wait, and
it does not change the other flows that Paho queues without the queue lock after a check of the connected flag,
or with no check:

- the acknowledgments of the QoS 2 flows (PUBREC of a received QoS 2 message, PUBCOMP of a PUBREL, PUBREL of a
  PUBREC) are queued on the receiver thread while it handles a packet. `CommsReceiver.stop()` does not wait for the
  packet that the receiver handles, so a shutdown of the connection on another thread (a forced disconnect, a
  keep-alive timeout, or a callback that throws) at that moment can let one be queued after `disconnected()`
  cleared the pending flows;
- the keep-alive ping (`ClientState.checkForActivity()`, on the ping thread, which the shutdown stops after
  `disconnected()`) checks the connected flag without the queue lock.

### Tests

`test/MqttDataProvider.qtest` has fake-broker tests for problems 3 and 4, with and without manual acknowledgments, and
`test/test-paho-ack-locking.py` (the `paho_ack_locking` test of `ctest`) checks the compiled classes of the jar:
the connected flag is checked and cleared, and the acknowledgments are queued, with the locks held that make an
acknowledgment atomic with a disconnect (a race that no deterministic behavioral test can make).

## Provenance

- Upstream source: https://github.com/eclipse-paho/paho.mqtt.java, tag `v1.2.5`, commit
  `570ed6eeaba81b0865821fed6de0d36142fedfde`. The tarball
  `https://codeload.github.com/eclipse-paho/paho.mqtt.java/tar.gz/570ed6eeaba81b0865821fed6de0d36142fedfde` has
  sha256 `751bf17c0ba37f5963deab4c5dc47707e6e0c57476a5bfa331f9b075a682c402` (the same archive is pinned in
  `debian/java-dependencies.json`).
- Upstream binary: `https://repo.maven.apache.org/maven2/org/eclipse/paho/org.eclipse.paho.mqttv5.client/1.2.5/org.eclipse.paho.mqttv5.client-1.2.5.jar`,
  sha256 `d71fe7fcd63dbeb5241b415c25af621acc55fc5e6ec65c036115d16a8e790188`.
- The release build compiled the classes with ECJ 3.21.0, the compiler of Tycho 1.7.0 (`tycho.version` in the
  upstream `pom.xml`), with `-1.8 -g`. Compiled that way, all 125 classes of the unpatched tag have the same code,
  line number and local variable tables as the classes in the release jar. Their bytes differ only in the order of
  their constant pools, which the Eclipse signing process rewrote (pack200 conditioning).
- Patched jar sha256: `2eeace564ce6a69c0561347c964259cfd66bc60dd00f97a9e2d68ec37d81bed7`.

## How the jar is made

`build-patched-jar.py` downloads the pinned inputs (or takes them from `--cache`), and verifies their sha256 (a
download that fails the check is deleted, never cached). It compiles the upstream source with and without the
patch, with ECJ 3.21.0 (`-1.8 -g`), and copies the release jar with these changes:

- The classes whose compiled bytes differ are replaced: the patched `CommsCallback`, `ClientState` and
  `ClientComms$ConnectBG` classes, and the classes of the same source files whose code is unchanged, but whose line
  number tables changed (`CommsCallback$State`, `ClientComms` and its other nested classes), so that all of them
  match the patched source.
- `CommsCallback$1.class` (the patch's `Runnable`) is added.
- The Eclipse signature (`META-INF/ECLIPSE_.SF`, `META-INF/ECLIPSE_.RSA`) and the per-entry digests of the manifest
  are removed, as they no longer verify.
- `Bundle-Version` is set to `1.2.5.qore1`.
- `META-INF/QORE-MODIFICATIONS.txt` states the modification.

All other members are copied with their upstream compressed bytes, CRCs and timestamps; the replaced and added
members and the changed metadata are stored uncompressed. The output therefore depends neither on the zlib of the
Python that runs the script nor on the JDK that runs ECJ (checked with JDK 8 and JDK 25). To rebuild the jar in the
source tree, run:

    third-party/paho-mqttv5-client/build-patched-jar.py --work /path/to/empty/scratch/dir

It needs Python 3.12 or later, `patch`, a Java 8 or later `java` launcher (`--java`), and network access unless
`--cache` has the inputs.

To verify a rebuild, compare its sha256 with the one above. If it differs, compare the members: `unzip -lv` lists
each member's CRC-32, size and method, which must be the same for both jars; a different CRC of a class means a
different compiler output (check the ECJ version), and a different method or compressed size of an unchanged member
means that it was recompressed instead of copied.

After a change to the patch, update the jar's sha256 here, in `qlib/java-provider-dependencies.sha256` and in
`debian/java-dependencies.json`, and regenerate the RPM vendor component pins (`rpm/vendor-sources.json`, see
`rpm/README.rst`), as the Debian inventory and `debian/copyright` are inputs of that component.

## License

Paho is made available under the Eclipse Public License v2.0 and the Eclipse Distribution License v1.0 (see
`about.html` in the jar, and the upstream `LICENSE`, `epl-v20` and `edl-v10` files). The patched files keep their
license headers; their contributor lists name the modification. The source of the modified jar is the upstream
source named above with the patch in this directory. The patch is made available under the same licenses as the
files it modifies.

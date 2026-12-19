# Patched Eclipse Paho MQTTv5 client

`qlib/MqttDataProvider/jar/org.eclipse.paho.mqttv5.client-1.2.5-qore1.jar` is a modified version of the Eclipse Paho
MQTTv5 client 1.2.5 (`org.eclipse.paho:org.eclipse.paho.mqttv5.client:1.2.5`). The MqttDataProvider module bundles
it instead of the release jar.

## The problem

In Paho 1.2.5, `CommsCallback.start()` starts a callback thread only when the state of the earlier one is
`STOPPED`; otherwise it waits in `while (!isRunning())` until a thread runs. When the connection is lost (or a
connect is aborted with a forced disconnect) while the callback thread is still in a callback, the shutdown only
flags the thread to stop. A connect that starts before the callback returns then finds the thread still running,
starts none, and waits forever: nothing sets the target state back to `RUNNING`.

The main case is a message or connected handler that sends a message after the connection was lost while it ran.
The send connects the client from the callback thread, and Paho's connect thread then waits for that thread to stop,
while the handler waits for the connect.

No Paho release has a fix. 1.2.5 is the latest release, and upstream `master` (commit 9c742c1d, 2024-01-19) has the
same `CommsCallback.start()`.

## The patch

`paho-1.2.5-commscallback-restart.patch` changes only `CommsCallback.java`:

- Each start increments a generation. A callback thread runs only while its own generation is the current one.
- `start()` also starts a new thread when the earlier one is only finishing (its target state is `STOPPED`). It does
  not wait for the earlier thread, so a connect made on that thread works.
- The earlier thread ends after its current callback, without ever processing the new connection's queues:
  - it checks its generation with the queue lock held before it takes an item, and `start()` clears the queues with
    that lock held after it ended the earlier generation;
  - it does not change the new thread's state (`current_state`, `callbackThread`), or the quiesce state;
  - it does not shut the new connection down if its callback throws;
  - it does not acknowledge a QoS 1 message of its connection on the new connection.
- `start()` no longer takes the queue lock with the lifecycle lock held, as an earlier thread can hold the queue lock
  while it reads its state.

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
- Patched jar sha256: `09fb051b2cfd34c23e0a8e1e92bdc4bf8df84e9274de0ca58f52cbd0c3392032`.

## How the jar is made

`build-patched-jar.py` downloads the pinned inputs (or takes them from `--cache`), verifies their sha256, applies the
patch to the upstream source, and compiles it with ECJ 3.21.0 (`-1.8 -g`). It then copies the release jar with
these changes:

- `CommsCallback.class` is replaced by the compiled patched class.
- `CommsCallback$1.class` (the patch's `Runnable`) is added.
- The Eclipse signature (`META-INF/ECLIPSE_.SF`, `META-INF/ECLIPSE_.RSA`) and the per-entry digests of the manifest
  are removed, as they no longer verify.
- `Bundle-Version` is set to `1.2.5.qore1`.
- `META-INF/QORE-MODIFICATIONS.txt` states the modification.

All other members keep their upstream bytes and timestamps, so the output is reproducible: it does not depend on
the JDK that runs ECJ (checked with JDK 8 and JDK 25). To rebuild the jar in the source tree, run:

    third-party/paho-mqttv5-client/build-patched-jar.py --work /path/to/empty/scratch/dir

It needs Python 3.12 or later, `patch`, a Java 8 or later `java` launcher (`--java`), and network access unless
`--cache` has the inputs. After a change to the patch, update the jar's sha256 here, in
`qlib/java-provider-dependencies.sha256` and in `debian/java-dependencies.json`.

## License

Paho is made available under the Eclipse Public License v2.0 and the Eclipse Distribution License v1.0 (see
`about.html` in the jar, and the upstream `LICENSE`, `epl-v20` and `edl-v10` files). The patched file keeps its
license header; its contributor list names the modification. The source of the modified jar is the upstream source
named above with the patch in this directory. The patch is made available under the same licenses as the file it
modifies.

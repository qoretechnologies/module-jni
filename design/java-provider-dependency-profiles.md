# Java Provider Dependency Profiles

## Purpose

Each Java-backed data provider runs in a classloader whose dependencies must be complete and internally
compatible. A dependency available to another provider or to a previous process can otherwise hide a missing JAR,
an incompatible SLF4J provider, or a logging bridge cycle.

Dependency qualification is initialization and release work. It does not add checks to provider action execution.

## Canonical declaration

The `%module-cmd(jni) add-relative-classpath` and `global-add-relative-classpath` directives in each provider's
`.qm` source are the canonical runtime-JAR inventory. `qore_java_provider_profile()` reads those directives and
attaches exactly one logging policy:

- `none`: the classpath contains no SLF4J API or provider;
- `slf4j-nop`: the classpath contains one compatible `slf4j-api` and `slf4j-nop` pair.

The helper emits `java-provider-profiles.tsv`. Source-tree, AOT-tree, install-tree, and fresh-process checks all
consume this inventory, so adding a runtime JAR cannot require four independently maintained lists.
Finalization independently scans every shipped `.qm` for JNI relative-classpath directives and rejects any module
without exactly one profile, including a new module that contains only a generated first-party JAR and would
therefore be invisible to the committed third-party checksum inventory.

## Static qualification

`validate-java-provider-profiles.py` resolves every path relative to the declaring module and fails for:

- a missing, escaping, duplicate, uncommitted, or undeclared JAR;
- a missing or stale checksum in `qlib/java-provider-dependencies.sha256`;
- multiple SLF4J APIs/providers, mismatched API/provider versions, missing provider classes named by service entries,
  or incompatible 1.x/2.x service mechanisms;
- a logging artifact under the `none` policy;
- a two-way Log4j, JUL, or Commons Logging bridge cycle;
- different versions of Jackson in any two providers, or an artifact of Jackson that more than one provider has and that
  one of them adds to its own class path (see below);
- a build/AOT/install copy whose SHA-256 differs from the source inventory.

Generated first-party `qore-dataprovider-*.jar` files are compared across staging roots but are intentionally omitted
from the committed checksum file because ZIP timestamps make rebuilt output non-reproducible. Every third-party JAR
is committed and checksummed.

The `validate-java-provider-profiles` target runs in both source and AOT builds. It depends on `qore-jni`, which
builds and stages all generated provider JARs before validation, including when the target is requested directly
in a parallel build. With `QORE_BUILD_AOT_MODULES=ON`, validation additionally requires every provider's `-qmod`
target. With AOT disabled, those targets are intentionally absent so the first pass of a bootstrap build can
install the binaries and sources before resolving cross-module AOT dependencies.

For example, the following configures and validates the source build before enabling AOT in the same build tree:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr -DQORE_BUILD_AOT_MODULES=OFF
cmake --build build --target validate-java-provider-profiles --parallel 4
ctest --test-dir build --output-on-failure -R '^java_provider_profile_'
# After installing this module and its external dependencies:
cmake -S . -B build -DQORE_BUILD_AOT_MODULES=ON
cmake --build build --target validate-java-provider-profiles --parallel 4
```

Use the installation prefix of the Qore installation being built against. CTest covers generated-JAR ordering,
profile installation, switching AOT modes, and rejection of missing qmod targets, missing JARs, and changed
dependency checksums. The Ubuntu and Alpine CI scripts run these profile tests after building.

### Libraries shared by providers

A provider that adds its JARs with `add-relative-classpath` has them in the class path of its own module. The JARs that
a provider adds with `global-add-relative-classpath` (Camel and Flyway, for example) are in the class path that every
Program shares. When a provider has a library in its own class path that another provider adds to the shared one, the
order in time decides (`QoreURLClassLoader.isOwnEntryEarlier()`, qore#10412):

- a provider that had the library first keeps it, with all of its classes and resources;
- if the shared class path had it first, the provider uses the shared one, which can be another version.

Each class loader notes the time when an entry is added, so the answer for a library does not change while a process
runs, whichever class is used first. Before, a class that a provider had not used yet came from the shared class path,
and the rest from its own: the JVM treats them as different classes, and fails with a `LinkageError`, also if both JARs
are identical.

`test/jni-library-order.qtest` has the list of the libraries that are on both kinds of class path, with their versions,
and fails for a new one: check that each provider works with both versions, and enter it there. Providers with a class
loader each cannot pass objects of the library to each other. So Jackson, which several providers have, is always added
with `global-add-relative-classpath`, and in the same version, as its artifacts work only with artifacts of the same
version. The Maven files take it from `jackson-bom`: update them together. An artifact that only one provider has can
stay in its own class path. The validator checks both rules. The test cases "reports with other Java data providers" and
"reports before and after other Java data providers are loaded" of `test/JasperReportsDataProvider.qtest` load the
providers together, in both orders.

## Dynamic qualification

Every declared provider is loaded in a fresh Qore process after installation. Both stdout and stderr must remain
empty and the process must succeed. There are no output allowlists: an SLF4J warning is a dependency-profile defect.

Source, AOT, and installed-tree checks each write an atomic JSON qualification report. The installed report also
records every fresh-process outcome without embedding process output in a successful artifact. CI retains all three
reports even when a check fails, together with the source revision and qore-test-base provenance, so release tooling
never has to infer qualification from logs.

When a provider dependency changes, update its `.qm` classpath directive, update the committed JAR, regenerate the
checksum inventory, rebuild all provider qmods, and run `check-java-logging.sh` against an empty install prefix.

## Tika parser profile

TikaDataProvider ships the Tika 3.4.0 text, HTML, XML and PDF modules. PDFBox extracts digital PDF
text. Blank pages and image-only PDFs can yield `no_text`; the provider does not bundle an OCR parser.
The parser list and runtime dependencies are resolved by `maven/tika/pom.xml`. To refresh them, run
`mvn -f maven/tika/pom.xml dependency:copy-dependencies -DincludeScope=runtime` into an empty output
directory. Update the Tika module classpath, JAR checksums and Debian/RPM vendor inventories together.
The Tika action tests check the shipped parser profile through inline bytes and a registered location
handler, including the `unsupported_parser` result for a detected format outside the profile.

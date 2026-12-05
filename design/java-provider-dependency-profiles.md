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
- a build/AOT/install copy whose SHA-256 differs from the source inventory.

Generated first-party `qore-dataprovider-*.jar` files are compared across staging roots but are intentionally omitted
from the committed checksum file because ZIP timestamps make rebuilt output non-reproducible. Every third-party JAR
is committed and checksummed.

The generated JARs are built in the build directory and staged next to the AOT qmods
(`build/qlib-qmod/<module>/jar/`); the build never writes them into the source `qlib/`. A file added there would
change the `CONFIGURE_DEPENDS` glob with which the module's jar directory is staged, so the next build would
reconfigure the tree, and a reconfigure in another environment (`sudo make install`) can change the rules of the
JAR targets, whose outputs CMake then deletes (qore#8631). The validator therefore looks a generated JAR up in the
`--generated-root` directory (the build directory) instead of the source root, both for the source check and as the
reference for the AOT and install copies; copies left in `qlib/` by an older build are removed at configure time.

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

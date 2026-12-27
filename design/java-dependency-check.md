# Weekly check of the shipped Java libraries

`test/docker_test/check-java-dependencies.py` compares the Java libraries that the module ships with the security
advisories of [osv.dev](https://osv.dev) and with the releases on Maven Central. It reads files only and can be run in a
source tree at any time:

    python3 test/docker_test/check-java-dependencies.py

## What is compared

- **Advisories:** every library of `debian/java-dependencies.json`, and every library that one of those jars contains
  (`META-INF/maven/**/pom.properties`). A jar that contains another library without that file is not seen this way.
- **Versions:** the libraries that `maven/*/pom.xml` name, and those under `direct` in
  `test/docker_test/java-dependency-exceptions.json` (libraries that the module uses directly but that have no
  `pom.xml`). Pre-releases do not count, and a version is only compared with versions of the same kind (`-jre`).

Each request to osv.dev also asks for a version with a known advisory. Without an answer for it, the result is
"unavailable" and not "no advisories".

## Result

| Exit status | Meaning |
|---|---|
| 0 | no advisory; newer versions and exceptions that match nothing anymore are listed |
| 1 | an advisory for a shipped version, or a library that Maven Central does not know |
| 2 | wrong usage, or a file of the module that cannot be read |
| 69 | a service could not be reached or gave a wrong answer, and no advisory was found |

## Decisions

`java-dependency-exceptions.json` holds decisions, each for exactly one version and with a reason:

- `advisories`: `id` (or an alias, such as the CVE number), `coordinate`, `version`, `reason`. Only for an advisory that
  was looked at and does not affect the module.
- `kept`: `coordinate`, `version`, `reason`. For a version that is kept although there is a newer one.

An update of the library ends the decision, and the check then lists the entry as unused.

## Job

The job `check-java-dependencies` in `.gitlab-ci.yml` runs only in a pipeline schedule with the variable
`QORE_JAVA_DEPENDENCY_CHECK` set to `1`; any other value fails the job. A scheduled pipeline has no other job, and it
leaves the commit's GitHub status alone. Exit status 69 ends the job with a warning.
`test/test-java-dependency-check.py` (ctest `java_dependency_check`) tests the script with a service of its own on
127.0.0.1.

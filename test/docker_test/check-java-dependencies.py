#!/usr/bin/env python3
# Copyright 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
"""Compares the Java libraries that the module ships with Maven Central and with a public list of security advisories.

- Every shipped library is looked up in the advisories of https://osv.dev: the libraries of
  debian/java-dependencies.json and the libraries that they contain (META-INF/maven/**/pom.properties).
- The libraries that maven/*/pom.xml name, and those listed under "direct" in the exceptions file, are compared with
  the newest release on Maven Central.

The exceptions file (java-dependency-exceptions.json) records decisions, each with a reason: "advisories" that do not
affect the module, and "kept" versions that are not updated.  An exception that matches nothing anymore is listed.

Only the public coordinates of the libraries are sent.  A redirect is only followed within the service.

Exit status:
  0   no advisory; newer versions and unused exceptions are only listed
  1   an advisory for a shipped version, or a library that Maven Central does not know
  2   wrong usage, or a file of the module that cannot be read
  69  a service could not be reached or did not answer correctly, and no advisory was found that is not accepted
"""

import argparse
import http.client
import io
import json
import re
import sys
import urllib.error
import urllib.parse
import urllib.request
import xml.etree.ElementTree as ET
import zipfile
from pathlib import Path

EX_UNAVAILABLE = 69
MAX_ANSWER = 32 * 1024 * 1024
OSV_BATCH = 500
POM = "{http://maven.apache.org/POM/4.0.0}"
COORDINATE = re.compile(r"[A-Za-z0-9_.-]+:[A-Za-z0-9_.-]+")
PRERELEASE = re.compile(
    r"(?i)(?:^|[.-])(?:alpha|beta|cr|dev|ea|incubating|m|pre|preview|rc|snapshot)[.-]?\d*(?:$|[.-])")
# a version with a known advisory: without an answer for it, "no advisories" says nothing
CONTROL = ("org.apache.logging.log4j:log4j-core", "2.14.1")


class CheckError(Exception):
    """A file of the module that cannot be read."""


class Unavailable(Exception):
    """A service that cannot be reached or gives a wrong answer."""


class NotFound(Exception):
    """The service has no such resource."""


def clean(text, size=1000):
    """Returns text from outside as one line without control characters, for the log."""
    return "".join(i for i in " ".join(str(text).split()) if i.isprintable())[:size]


class SameService(urllib.request.HTTPRedirectHandler):
    """Follows redirects only within the service that was asked."""

    def redirect_request(self, req, fp, code, msg, headers, newurl):
        # urllib would read the body of the redirect without a limit; a closed one reads as empty
        fp.close()
        old, new = (urllib.parse.urlsplit(i) for i in (req.full_url, newurl))
        if (old.scheme, old.netloc) != (new.scheme, new.netloc):
            raise Unavailable(f"{req.full_url}: a redirect to another service")
        return super().redirect_request(req, fp, code, msg, headers, newurl)


OPENER = urllib.request.build_opener(SameService)


def fetch(url, timeout, data=None):
    headers = {"User-Agent": "java-dependency-check"}
    if data is not None:
        headers["Content-Type"] = "application/json"
        data = json.dumps(data).encode()
    try:
        with OPENER.open(urllib.request.Request(url, data, headers), timeout=timeout) as answer:
            body = answer.read(MAX_ANSWER + 1)
    except urllib.error.HTTPError as err:
        err.close()
        if err.code == 404:
            raise NotFound(url) from None
        raise Unavailable(f"{url}: HTTP status {err.code}") from None
    except (OSError, ValueError, http.client.HTTPException) as err:
        raise Unavailable(f"{url}: {err}") from None
    if len(body) > MAX_ANSWER:
        raise Unavailable(f"{url}: the answer has more than {MAX_ANSWER} bytes")
    return body


def fetch_json(url, timeout, data=None):
    try:
        answer = json.loads(fetch(url, timeout, data))
    except NotFound:
        raise Unavailable(f"{url}: HTTP status 404") from None
    except (ValueError, RecursionError) as err:
        raise Unavailable(f"{url}: {err}") from None
    if not isinstance(answer, dict):
        raise Unavailable(f"{url}: not a JSON object")
    return answer


def version_key(version):
    """Orders release versions: numbers by value, and a longer version after its prefix ("1.1" < "1.1.1")."""
    return [(1, int(part), "") if part.isdigit() else (0, 0, part.lower())
            for part in re.findall(r"\d+|[A-Za-z]+", version)]


def is_release(version):
    return bool(re.fullmatch(r"[0-9][A-Za-z0-9._+-]{0,99}", version)) and not PRERELEASE.search(version)


def flavor(version):
    """The text part of a version, such as "jre" in 33.7.2-jre: only versions of the same flavor are compared."""
    return "".join(re.findall(r"[A-Za-z]+", version)).lower()


def load_json(path):
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError) as err:
        raise CheckError(f"{path}: {err}") from None
    if not isinstance(data, dict):
        raise CheckError(f"{path}: not a JSON object")
    return data


def embedded_coordinates(path):
    """Returns the (name, version) pairs of the libraries that a jar contains."""
    found = set()
    try:
        with zipfile.ZipFile(path) as jar:
            for name in jar.namelist():
                if re.fullmatch(r"META-INF/maven/.+/pom\.properties", name):
                    text = jar.read(name).decode("utf-8", "replace")
                    values = dict(line.split("=", 1) for line in text.splitlines()
                                  if "=" in line and not line.startswith("#"))
                    group, artifact, version = (values.get(i, "").strip() for i in ("groupId", "artifactId", "version"))
                    if group and artifact and version:
                        found.add((f"{group}:{artifact}", version))
    except (OSError, zipfile.BadZipFile) as err:
        raise CheckError(f"{path}: {err}") from None
    return found


def shipped_libraries(root):
    """Returns {(name, version): the jars that have it}."""
    libraries = {}
    listed = load_json(root / "debian/java-dependencies.json").get("dependencies")
    if not listed:
        raise CheckError("debian/java-dependencies.json has no dependencies")
    for jar, info in listed.items():
        parts = str(info.get("coordinate", "")).split(":")
        if len(parts) < 3:
            raise CheckError(f"debian/java-dependencies.json: {jar} has no coordinate")
        libraries.setdefault((":".join(parts[:2]), parts[-1]), set()).add(jar)
        for path in info.get("paths", ()):
            for key in embedded_coordinates(root / path):
                libraries.setdefault(key, set()).add(jar)
    return libraries


def pom_libraries(root):
    """Returns {name: the versions that maven/*/pom.xml give, None for a version that a BOM gives}."""
    names = {}
    poms = sorted(root.glob("maven/*/pom.xml"))
    if not poms:
        raise CheckError("maven/*/pom.xml: no such file")
    for path in poms:
        try:
            tree = ET.parse(path)
        except (OSError, ET.ParseError) as err:
            raise CheckError(f"{path}: {err}") from None
        properties = {e.tag.rpartition("}")[2]: (e.text or "").strip() for e in tree.iterfind(f"{POM}properties/*")}
        for dep in tree.iter(f"{POM}dependency"):
            values = [re.sub(r"\$\{([^}]+)\}", lambda m: properties.get(m[1], m[0]),
                             (dep.findtext(POM + i) or "").strip()) for i in ("groupId", "artifactId", "version")]
            name = ":".join(values[:2])
            if not COORDINATE.fullmatch(name) or "$" in values[2]:
                raise CheckError(f"{path}: cannot read the dependency {':'.join(values)}")
            names.setdefault(name, set()).add(values[2] or None)
    return names


def load_exceptions(path):
    data = load_json(path)
    if set(data) - {"direct", "advisories", "kept"}:
        raise CheckError(f"{path}: unknown keys {sorted(set(data) - {'direct', 'advisories', 'kept'})}")
    for kind, keys in (("advisories", {"id", "coordinate", "version", "reason"}),
                       ("kept", {"coordinate", "version", "reason"})):
        for entry in data.get(kind, ()):
            if set(entry) != keys or not all(isinstance(i, str) and i.strip() for i in entry.values()):
                raise CheckError(f"{path}: an entry of {kind!r} needs exactly the texts {sorted(keys)}: {entry}")
    return data


def advisory_ids(keys, url, timeout, ids, unavailable):
    """Adds the IDs of the advisories for the given libraries to ids, also when a later answer is missing or wrong.

    A wrong part of an answer is added to the list unavailable, and the rest of the answer is used.
    """
    # the control query is part of each request
    pending = [(key, None) for key in [CONTROL, *keys]]
    control = False
    while pending:
        answer = fetch_json(url + "/v1/querybatch", timeout, {"queries": [
            {"package": {"ecosystem": "Maven", "name": name}, "version": version,
             **({"page_token": t} if t else {})}
            for (name, version), t in pending]})
        results = answer.get("results")
        if not isinstance(results, list) or len(results) != len(pending):
            raise Unavailable(f"{url}: the answer has not one result for each query")
        following = []
        for (key, _), result in zip(pending, results):
            try:
                result = result or {}
                vulns = list(result.get("vulns") or ())
                token = result.get("next_page_token")
            except (AttributeError, TypeError) as err:
                unavailable.append(f"{url}: a wrong answer for {':'.join(key)}: {err!r}")
                continue
            for i in vulns:
                i = i.get("id") if isinstance(i, dict) else None
                if not isinstance(i, str):
                    unavailable.append(f"{url}: a wrong answer for {':'.join(key)}: an advisory without an ID")
                    continue
                if key == CONTROL:
                    control = True
                if key != CONTROL or key in keys:
                    ids.setdefault(key, []).append(i)
            if token:
                following.append((key, token))
        pending = following
    if not control:
        raise Unavailable(f"{url}: no advisory for {':'.join(CONTROL)}, which has known ones")


def advisory_details(i, name, url, timeout):
    """Returns (aliases, severity, fixed versions, summary), or None for a withdrawn advisory."""
    info = fetch_json(f"{url}/v1/vulns/{urllib.parse.quote(i, safe='')}", timeout)
    try:
        if info.get("withdrawn"):
            return None
        fixed = {e["fixed"] for a in info.get("affected") or () if (a.get("package") or {}).get("name") == name
                 for r in a.get("ranges") or () for e in r.get("events") or () if "fixed" in e}
        if not all(isinstance(e, str) and len(e) <= 100 for e in fixed):
            raise ValueError("a fixed version is not a text of at most 100 characters")
        return ([str(a) for a in info.get("aliases") or ()],
                (info.get("database_specific") or {}).get("severity") or "unknown",
                sorted(fixed, key=version_key), clean(info.get("summary") or "", 160))
    except (AttributeError, KeyError, TypeError, ValueError) as err:
        raise Unavailable(f"{url}: a wrong answer for {i}: {err!r}") from None


def find_advisories(libraries, url, timeout, unavailable):
    """Yields (name, version, id, aliases, severity, fixed versions, summary).

    Each advisory that the service names is reported, also when its details or other answers are missing; what is
    missing is added to the list unavailable.
    """
    keys = sorted(libraries)
    ids = {}
    for start in range(0, len(keys), OSV_BATCH):
        try:
            advisory_ids(keys[start:start + OSV_BATCH], url, timeout, ids, unavailable)
        except Unavailable as err:
            unavailable.append(str(err))
    for key in keys:
        for i in dict.fromkeys(ids.get(key, ())):
            try:
                details = advisory_details(i, key[0], url, timeout)
            except Unavailable as err:
                unavailable.append(str(err))
                details = ([], "unknown", [], "its details are not available")
            if details:
                yield (*key, i, *details)


def newest_release(name, version, url, timeout):
    """Returns the newest release of the same flavor as the given version."""
    group, artifact = name.split(":")
    path = f"{url}/{group.replace('.', '/')}/{artifact}/maven-metadata.xml"
    body = fetch(path, timeout)
    if b"<!DOCTYPE" in body:
        raise Unavailable(f"{path}: not a Maven metadata file")
    try:
        versions = [e.text or "" for e in ET.parse(io.BytesIO(body)).iterfind("versioning/versions/version")]
    except (ET.ParseError, LookupError, ValueError) as err:
        raise Unavailable(f"{path}: {err}") from None
    versions = [i for i in versions if is_release(i) and flavor(i) == flavor(version)]
    if not versions:
        raise Unavailable(f"{path}: no release")
    return max(versions, key=version_key)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    here = Path(__file__).resolve()
    parser.add_argument("--root", type=Path, default=here.parents[2], help="the module's source directory")
    parser.add_argument("--exceptions", type=Path, default=here.with_name("java-dependency-exceptions.json"))
    parser.add_argument("--osv-url", default="https://api.osv.dev")
    parser.add_argument("--maven-url", default="https://repo.maven.apache.org/maven2")
    parser.add_argument("--timeout", type=float, default=60, help="seconds for the connection and for each read")
    args = parser.parse_args()

    libraries = shipped_libraries(args.root)
    exceptions = load_exceptions(args.exceptions)
    versions = {}
    for name, version in libraries:
        versions.setdefault(name, set()).add(version)
    direct = pom_libraries(args.root)
    for name in exceptions.get("direct", ()):
        if name not in versions:
            raise CheckError(f"{args.exceptions}: the module does not ship {name}")
        direct.setdefault(name, {None})
    # the shipped versions; the version of a pom that is not shipped (a BOM) is only used for the build
    direct = {name: versions.get(name) or {i for i in wanted if i} for name, wanted in direct.items()}

    failed = False
    unavailable = []
    unused = {json.dumps(e, sort_keys=True) for k in ("advisories", "kept") for e in exceptions.get(k, ())}
    print(f"{len(libraries)} shipped libraries, {sum(map(bool, direct.values()))} compared with Maven Central, "
          f"{sum(1 for name, i in direct.items() if i and name not in versions)} of them only used for the build")

    for name, version, i, aliases, severity, fixed, summary in find_advisories(
            libraries, args.osv_url, args.timeout, unavailable):
        allowed = [e for e in exceptions.get("advisories", ())
                   if e["id"] in (i, *aliases) and (e["coordinate"], e["version"]) == (name, version)]
        unused -= {json.dumps(e, sort_keys=True) for e in allowed}
        text = clean(f"{name} {version}: {' '.join([i, *aliases])} ({severity}), "
                     f"fixed in {', '.join(fixed) or 'no known version'}: {summary}")
        if allowed:
            print(f"accepted: {text}\n    reason: {allowed[0]['reason']}")
        else:
            failed = True
            print(f"ADVISORY: {text}\n    in: {', '.join(sorted(libraries[name, version]))}")

    for name, wanted in sorted(direct.items()):
        if not wanted:
            print(f"not compared: {name} is not shipped and its pom.xml has no version")
        for version in sorted(wanted, key=version_key):
            kept = [e for e in exceptions.get("kept", ()) if (e["coordinate"], e["version"]) == (name, version)]
            unused -= {json.dumps(e, sort_keys=True) for e in kept}
            if kept:
                print(f"kept: {name} {version}: {kept[0]['reason']}")
                continue
            try:
                newest = newest_release(name, version, args.maven_url, args.timeout)
            except NotFound:
                failed = True
                print(f"UNKNOWN: {name} is not on Maven Central")
            except Unavailable as err:
                unavailable.append(str(err))
            else:
                if version_key(newest) > version_key(version):
                    print(f"newer: {name} {version} -> {newest}")

    if not unavailable:
        for entry in sorted(unused):
            print(f"unused exception: {entry}")
    for text in unavailable:
        print(f"unavailable: {clean(text)}", file=sys.stderr)
    if failed:
        return 1
    return EX_UNAVAILABLE if unavailable else 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except CheckError as error:
        print(f"error: {error}", file=sys.stderr)
        sys.exit(2)

#!/usr/bin/env python3
"""Regression tests for Java provider dependency-profile qualification."""

import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
import zipfile


class JavaProviderProfileTest(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.base = Path(self.temporary.name)
        self.root = self.base / "qlib"
        self.module = self.root / "ExampleDataProvider"
        self.jar_dir = self.module / "jar"
        self.jar_dir.mkdir(parents=True)
        self.profiles = self.base / "profiles.tsv"
        self.validator = Path(sys.argv[1]).resolve()

    def tearDown(self):
        self.temporary.cleanup()

    def make_jar(self, name, entries=None, marker=b"fixture"):
        path = self.jar_dir / name
        with zipfile.ZipFile(path, "w") as archive:
            archive.writestr("fixture", marker)
            for entry, value in (entries or {}).items():
                archive.writestr(entry, value)
        return path

    def write_profile(self, policy, jars):
        lines = ["# module\tlogging-policy\truntime-jar"]
        lines.extend(
            f"ExampleDataProvider\t{policy}\t./jar/{jar}"
            for jar in jars
        )
        self.profiles.write_text("\n".join(lines) + "\n", encoding="utf-8")

    def run_validator(self, *extra):
        return subprocess.run(
            [sys.executable, str(self.validator), "--profiles", str(self.profiles),
             "--root", str(self.root), *map(str, extra)],
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )

    def make_valid_slf4j(self):
        self.make_jar("slf4j-api-2.0.16.jar")
        self.make_jar("slf4j-nop-2.0.16.jar", {
            "META-INF/services/org.slf4j.spi.SLF4JServiceProvider":
                "org.slf4j.nop.NOPServiceProvider\n",
            "org/slf4j/nop/NOPServiceProvider.class": b"fixture",
        })

    def test_valid_slf4j_nop_profile(self):
        self.make_valid_slf4j()
        self.write_profile("slf4j-nop", (
            "slf4j-api-2.0.16.jar", "slf4j-nop-2.0.16.jar"))
        result = self.run_validator()
        self.assertEqual(0, result.returncode, result.stderr)

    def test_version_mismatch_is_rejected(self):
        self.make_jar("slf4j-api-2.0.16.jar")
        self.make_jar("slf4j-nop-2.0.15.jar", {
            "META-INF/services/org.slf4j.spi.SLF4JServiceProvider":
                "org.slf4j.nop.NOPServiceProvider\n",
            "org/slf4j/nop/NOPServiceProvider.class": b"fixture",
        })
        self.write_profile("slf4j-nop", (
            "slf4j-api-2.0.16.jar", "slf4j-nop-2.0.15.jar"))
        result = self.run_validator()
        self.assertNotEqual(0, result.returncode)
        self.assertIn("differ", result.stderr)

    def test_duplicate_provider_is_rejected(self):
        self.make_valid_slf4j()
        self.make_jar("slf4j-simple-2.0.16.jar", {
            "META-INF/services/org.slf4j.spi.SLF4JServiceProvider":
                "org.slf4j.simple.SimpleServiceProvider\n",
            "org/slf4j/simple/SimpleServiceProvider.class": b"fixture",
        })
        self.write_profile("slf4j-nop", (
            "slf4j-api-2.0.16.jar", "slf4j-nop-2.0.16.jar",
            "slf4j-simple-2.0.16.jar"))
        result = self.run_validator()
        self.assertNotEqual(0, result.returncode)
        self.assertIn("expected one logging provider JAR", result.stderr)

    def test_bridge_cycle_is_rejected(self):
        self.make_valid_slf4j()
        self.make_jar("log4j-to-slf4j-2.24.3.jar")
        self.make_jar("log4j-slf4j2-impl-2.24.3.jar")
        self.write_profile("slf4j-nop", (
            "slf4j-api-2.0.16.jar", "slf4j-nop-2.0.16.jar",
            "log4j-to-slf4j-2.24.3.jar", "log4j-slf4j2-impl-2.24.3.jar"))
        result = self.run_validator()
        self.assertNotEqual(0, result.returncode)
        self.assertIn("logging bridge cycle", result.stderr)

    def test_missing_service_provider_class_is_rejected(self):
        self.make_jar("slf4j-api-2.0.16.jar")
        self.make_jar("slf4j-nop-2.0.16.jar", {
            "META-INF/services/org.slf4j.spi.SLF4JServiceProvider":
                "org.slf4j.nop.NOPServiceProvider\n",
        })
        self.write_profile("slf4j-nop", (
            "slf4j-api-2.0.16.jar", "slf4j-nop-2.0.16.jar"))
        result = self.run_validator()
        self.assertNotEqual(0, result.returncode)
        self.assertIn("provider class is missing", result.stderr)

    def test_staged_content_must_match_source(self):
        source = self.make_jar("qore-dataprovider-example.jar", marker=b"source")
        self.write_profile("none", (source.name,))
        staged_root = self.base / "staged"
        staged_jar_dir = staged_root / "ExampleDataProvider" / "jar"
        staged_jar_dir.mkdir(parents=True)
        with zipfile.ZipFile(staged_jar_dir / source.name, "w") as archive:
            archive.writestr("fixture", b"different")
        result = self.run_validator(
            "--root", staged_root, "--reference-root", self.root)
        self.assertNotEqual(0, result.returncode)
        self.assertIn("differs from source", result.stderr)

    def test_structured_report_is_atomic_and_records_success_or_failure(self):
        report = self.base / "qualification" / "profile.json"
        self.make_valid_slf4j()
        self.write_profile("slf4j-nop", (
            "slf4j-api-2.0.16.jar", "slf4j-nop-2.0.16.jar"))
        result = self.run_validator("--scope", "source", "--report", report)
        self.assertEqual(0, result.returncode, result.stderr)
        payload = json.loads(report.read_text(encoding="utf-8"))
        self.assertTrue(payload["complete"])
        self.assertEqual("source", payload["qualification"]["scope"])
        self.assertEqual(1, payload["qualification"]["module_count"])
        self.assertEqual(2, payload["qualification"]["runtime_jar_declarations"])
        self.assertEqual([], payload["errors"])

        self.write_profile("none", ("slf4j-api-2.0.16.jar",))
        result = self.run_validator("--scope", "source", "--report", report)
        self.assertNotEqual(0, result.returncode)
        payload = json.loads(report.read_text(encoding="utf-8"))
        self.assertFalse(payload["complete"])
        self.assertTrue(payload["errors"])
        self.assertEqual([], list(report.parent.glob(".*.tmp.*")))

    def test_source_archive_requires_exact_inventory_and_bytes(self):
        jar = self.make_jar("example-1.jar")
        self.write_profile("none", (jar.name,))
        checksums = self.base / "dependencies.sha256"
        path = "qlib/ExampleDataProvider/jar/example-1.jar"
        checksums.write_text(hashlib.sha256(jar.read_bytes()).hexdigest() + "  " + path + "\n")
        args = ("--source-archive", "--checksums", checksums)
        self.assertEqual(0, self.run_validator(*args).returncode)

        self.make_jar("undeclared-1.jar")
        result = self.run_validator(*args)
        self.assertNotEqual(0, result.returncode)
        self.assertIn("not declared by a provider", result.stderr)
        (self.jar_dir / "undeclared-1.jar").unlink()

        self.make_jar(jar.name, marker=b"changed")
        result = self.run_validator(*args)
        self.assertNotEqual(0, result.returncode)
        self.assertIn("checksum mismatch", result.stderr)

    def test_source_archive_requires_checksums(self):
        result = self.run_validator("--source-archive")
        self.assertNotEqual(0, result.returncode)
        self.assertIn("requires --checksums", result.stderr)

    def test_source_archive_rejects_stale_checksum_entries(self):
        jar = self.make_jar("example-1.jar")
        self.write_profile("none", (jar.name,))
        checksums = self.base / "dependencies.sha256"
        digest = hashlib.sha256(jar.read_bytes()).hexdigest()
        checksums.write_text(digest + "  qlib/ExampleDataProvider/jar/example-1.jar\n"
                            + digest + "  qlib/ExampleDataProvider/jar/absent-1.jar\n")
        result = self.run_validator("--source-archive", "--checksums", checksums)
        self.assertNotEqual(0, result.returncode)
        self.assertIn("checksum inventory contains undeclared JARs", result.stderr)

    def test_generated_root_validates_source_without_generated_jar_in_source_tree(self):
        self.make_jar("example-1.jar")
        generated_root = self.base / "build-qlib-qmod"
        generated_jar_dir = generated_root / "ExampleDataProvider" / "jar"
        generated_jar_dir.mkdir(parents=True)
        generated_jar = generated_jar_dir / "qore-dataprovider-example.jar"
        with zipfile.ZipFile(generated_jar, "w") as archive:
            archive.writestr("fixture", b"generated")
        self.write_profile("none", ("example-1.jar", generated_jar.name))
        self.assertFalse((self.jar_dir / generated_jar.name).exists())

        result = self.run_validator("--generated-root", generated_root)
        self.assertEqual(0, result.returncode, result.stderr)

        generated_jar.unlink()
        result = self.run_validator("--generated-root", generated_root)
        self.assertNotEqual(0, result.returncode)
        self.assertIn("missing runtime JAR", result.stderr)

    def test_generated_root_with_reference_root_checks_installed_generated_jar(self):
        self.make_jar("example-1.jar", marker=b"thirdparty")
        generated_root = self.base / "build-qlib-qmod"
        generated_jar_dir = generated_root / "ExampleDataProvider" / "jar"
        generated_jar_dir.mkdir(parents=True)
        with zipfile.ZipFile(generated_jar_dir / "qore-dataprovider-example.jar", "w") as archive:
            archive.writestr("fixture", b"generated")

        installed_root = self.base / "installed"
        installed_jar_dir = installed_root / "ExampleDataProvider" / "jar"
        installed_jar_dir.mkdir(parents=True)
        with zipfile.ZipFile(installed_jar_dir / "example-1.jar", "w") as archive:
            archive.writestr("fixture", b"thirdparty")
        with zipfile.ZipFile(installed_jar_dir / "qore-dataprovider-example.jar", "w") as archive:
            archive.writestr("fixture", b"generated")

        self.write_profile("none", ("example-1.jar", "qore-dataprovider-example.jar"))
        result = self.run_validator(
            "--root", installed_root,
            "--reference-root", self.root,
            "--generated-root", generated_root)
        self.assertEqual(0, result.returncode, result.stderr)

        with zipfile.ZipFile(installed_jar_dir / "qore-dataprovider-example.jar", "w") as archive:
            archive.writestr("fixture", b"tampered")
        result = self.run_validator(
            "--root", installed_root,
            "--reference-root", self.root,
            "--generated-root", generated_root)
        self.assertNotEqual(0, result.returncode)
        self.assertIn("differs from source", result.stderr)

    def test_substituted_staged_jar_caught_against_independent_binary_root(self):
        # Matches check-java-logging.sh layout: binary root holds flat qore-dataprovider-*.jar,
        # while aot_root holds <Provider>/jar/qore-dataprovider-*.jar.
        self.make_jar("example-1.jar", marker=b"thirdparty")
        build_dir = self.base / "build"
        build_dir.mkdir(parents=True)
        with zipfile.ZipFile(build_dir / "qore-dataprovider-example.jar", "w") as archive:
            archive.writestr("org/qore/dataprovider/example/Example.class", b"real-example")

        aot_root = build_dir / "qlib-qmod"
        aot_jar_dir = aot_root / "ExampleDataProvider" / "jar"
        aot_jar_dir.mkdir(parents=True)
        with zipfile.ZipFile(aot_jar_dir / "example-1.jar", "w") as archive:
            archive.writestr("fixture", b"thirdparty")
        # Substitute another valid provider JAR in the staged AOT directory
        with zipfile.ZipFile(aot_jar_dir / "qore-dataprovider-example.jar", "w") as archive:
            archive.writestr("org/qore/dataprovider/jdbc/Jdbc.class", b"substituted-jdbc")

        self.write_profile("none", ("example-1.jar", "qore-dataprovider-example.jar"))
        result = self.run_validator(
            "--root", aot_root,
            "--reference-root", self.root,
            "--generated-root", build_dir)
        self.assertNotEqual(0, result.returncode)
        self.assertIn("differs from source", result.stderr)

    def test_same_root_and_generated_root_with_reference_root_is_rejected(self):
        self.make_jar("example-1.jar", marker=b"thirdparty")
        aot_root = self.base / "qlib-qmod"
        aot_jar_dir = aot_root / "ExampleDataProvider" / "jar"
        aot_jar_dir.mkdir(parents=True)
        with zipfile.ZipFile(aot_jar_dir / "example-1.jar", "w") as archive:
            archive.writestr("fixture", b"thirdparty")
        with zipfile.ZipFile(aot_jar_dir / "qore-dataprovider-example.jar", "w") as archive:
            archive.writestr("fixture", b"generated")

        self.write_profile("none", ("example-1.jar", "qore-dataprovider-example.jar"))
        result = self.run_validator(
            "--root", aot_root,
            "--reference-root", self.root,
            "--generated-root", aot_root)
        self.assertNotEqual(0, result.returncode)
        self.assertIn("must not be the same directory", result.stderr)

    def test_stale_generated_jar_in_source_tree_is_rejected(self):
        self.make_jar("example-1.jar", marker=b"thirdparty")
        self.make_jar("qore-dataprovider-example.jar", marker=b"stale-source")
        build_dir = self.base / "build"
        build_dir.mkdir(parents=True)
        with zipfile.ZipFile(build_dir / "qore-dataprovider-example.jar", "w") as archive:
            archive.writestr("fixture", b"fresh-build")

        self.write_profile("none", ("example-1.jar", "qore-dataprovider-example.jar"))
        result = self.run_validator("--generated-root", build_dir)
        self.assertNotEqual(0, result.returncode)
        self.assertIn("must not exist in source tree", result.stderr)


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])

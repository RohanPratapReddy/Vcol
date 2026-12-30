# Making a release

Steps from the last change to the packages.

> **Status:** draft. There has been no release yet, so this process has never been used.

## Preparing

1. Decide the number by the [rules](../releases/versioning-policy.md).
2. Write it into all places: `Makefile`, `CMakeLists.txt`, `vcol.h`, `pyproject.toml`, `Cargo.toml` and the packages of the other languages.
3. Complete the [changelog](../releases/CHANGELOG.md), and [Upgrading](../releases/upgrading.md) if something has to be done.
4. Bring NOTICE up to date.

## Checking

1. All tests of [Tests](testing.md), on every system.
2. Fuzzing for some hours.
3. Files written by the last release are read, or refused with a clear message.
4. Install every package on an empty computer and run its first example.
5. Run the release workflow by hand once: it then only goes to the test registry.

## Publishing

The maintainer makes a tag `vX.Y.Z`. The workflow `release.yml` compares it with the version of the package, builds the source archive, wheels and C archives, tries them from the test registry, and publishes them. **What was published cannot be taken back,** only marked as bad.

## Afterwards

Install from the registries once more, and watch the issues. For a mistake that endangers data, publish a corrected version and say so at the top of the changelog.

---

[Back to the overview](README.md)

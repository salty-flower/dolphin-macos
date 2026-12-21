# Builds plugins/quarantine-action of this repository as a Craft package, so
# that Craft's packager collects it with Dolphin and bundles its dependencies.
# The source is this repository's own tree, not a download.

from pathlib import Path

import info
from Package.CMakePackageBase import CMakePackageBase


class subinfo(info.infoclass):
    def setTargets(self):
        self.svnTargets["master"] = ""
        self.defaultTarget = "master"
        self.displayName = "Remove Quarantine action"
        self.description = "Dolphin context-menu action that removes macOS com.apple.quarantine"

    def setDependencies(self):
        self.runtimeDependencies["virtual/base"] = None
        self.buildDependencies["kde/frameworks/extra-cmake-modules"] = None
        self.runtimeDependencies["libs/qt/qtbase"] = None
        self.runtimeDependencies["kde/frameworks/tier1/kcoreaddons"] = None
        self.runtimeDependencies["kde/frameworks/tier3/kio"] = None


class Package(CMakePackageBase):
    def __init__(self, **kwargs):
        super().__init__(**kwargs)

    def sourceDir(self):
        # <repo>/craft/blueprints/<category>/quarantine-action -> <repo>/plugins/quarantine-action
        return Path(self.blueprintDir()).parents[3] / "plugins" / "quarantine-action"

    def sourceRevision(self):
        # Craft records a revision of the source in its install database; the
        # source is this repository, so use its HEAD.
        import subprocess

        try:
            return subprocess.check_output(["git", "-C", str(self.sourceDir()), "rev-parse", "HEAD"], text=True).strip()
        except (OSError, subprocess.CalledProcessError):
            return "unknown"

    def fetch(self):
        return True

    def unpack(self):
        return True

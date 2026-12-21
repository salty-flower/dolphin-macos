# Dolphin for the redistributable macOS bundle.
#
# Differences from craft-blueprints-kde's own dolphin.py:
#  - ffmpegthumbs and libs/ffmpeg stay out (KDE's cached FFmpeg is --enable-nonfree)
#  - kde/plasma/breeze is a dependency, so the Breeze style plugin is bundled
#  - kioworker and friends are moved where MacBasePackager's merge puts them
#    next to the executable (see preArchive)
#  - the package is a .app packed into .tar.xz instead of a .dmg, because
#    MacDMGPackager needs dmgbuild, which Craft does not provide

import shutil
from pathlib import Path

import info
import utils
from Blueprints.CraftPackageObject import CraftPackageObject
from CraftBase import InitGuard
from CraftCore import CraftCore
from Packager.MacBasePackager import MacBasePackager
from Utils import CraftHash
from VersionInfo import VersionInfo


class subinfo(info.infoclass):
    def setTargets(self):
        # The default version.ini is found by walking up from the blueprint, which
        # does not lead to kde/ from this override directory; point at it directly.
        kdeDir = CraftPackageObject.get("kde").filePath
        self.versionInfo = VersionInfo(subinfo=self, fileName=Path(kdeDir) / "version.ini")
        self.versionInfo.setDefaultValues()

        self.description = "Dolphin is a lightweight file manager. It has been designed with ease of use and simplicity in mind, while still allowing flexibility and customisation. This means that you can do your file management exactly the way you want to do it."
        self.webpage = "https://www.kde.org/applications/system/dolphin/"
        self.displayName = "Dolphin"

    def setDependencies(self):
        self.runtimeDependencies["libs/qt/qtbase"] = None
        self.runtimeDependencies["libs/qt/qtimageformats"] = None
        self.runtimeDependencies["libs/qt/qtmultimedia"] = None
        self.runtimeDependencies["kde/frameworks/tier2/kdoctools"] = None
        self.runtimeDependencies["kde/frameworks/tier3/kcmutils"] = None
        self.runtimeDependencies["kde/frameworks/tier3/knewstuff"] = None
        self.runtimeDependencies["kde/frameworks/tier1/kcoreaddons"] = None
        self.runtimeDependencies["kde/frameworks/tier1/ki18n"] = None
        self.runtimeDependencies["kde/frameworks/tier1/kimageformats"] = None
        self.runtimeDependencies["kde/frameworks/tier1/kdbusaddons"] = None
        self.runtimeDependencies["kde/frameworks/tier3/kbookmarks"] = None
        self.runtimeDependencies["kde/frameworks/tier1/kconfig"] = None
        self.runtimeDependencies["kde/frameworks/tier3/kio"] = None
        self.runtimeDependencies["kde/frameworks/tier3/kparts"] = None
        self.runtimeDependencies["kde/frameworks/tier1/solid"] = None
        self.runtimeDependencies["kde/frameworks/tier3/kiconthemes"] = None
        self.runtimeDependencies["kde/frameworks/tier2/kcompletion"] = None
        self.runtimeDependencies["kde/frameworks/tier3/ktexteditor"] = None
        self.runtimeDependencies["kde/frameworks/tier1/kwindowsystem"] = None
        self.runtimeDependencies["kde/frameworks/tier3/knotifications"] = None
        self.runtimeDependencies["kde/frameworks/tier2/kfilemetadata"] = None
        self.runtimeDependencies["kde/kdenetwork/kio-extras"] = None
        self.runtimeDependencies["kde/frameworks/tier1/kuserfeedback"] = None
        self.runtimeDependencies["kde/plasma/breeze"] = None
        # thumbnails for video, PDF and Office files through macOS Quick Look
        self.runtimeDependencies["kde/applications/quicklook-thumbnailer"] = None
        # context-menu action to strip macOS com.apple.quarantine without following symlinks
        self.runtimeDependencies["kde/applications/quarantine-action"] = None


class TarAppPackager(MacBasePackager):
    """Builds the .app the way MacDMGPackager does and stops before the disk image."""

    @InitGuard.init_once
    def __init__(self, **kwargs):
        super().__init__(**kwargs)

    def setDefaults(self, defines):
        defines = super().setDefaults(defines)
        defines["setupname"] = f"{defines['setupname']}.tar.xz"
        return defines

    def createPackage(self):
        defines = self.setDefaults(self.defines)
        if not self.internalCreatePackage(defines):
            return False
        appPath = self.getMacAppPath(defines)
        if not appPath:
            return False

        dest = Path(defines["setupname"])
        if dest.exists():
            utils.deleteFile(dest)
        CraftCore.log.info(f"Packing {appPath} into {dest}")
        if not utils.system(["tar", "-C", str(appPath.parent), "-cJf", str(dest), appPath.name]):
            return False
        CraftHash.createDigestFiles(str(dest))
        return True


class Package(CraftPackageObject.get("kde").pattern):
    def __init__(self, **kwargs):
        super().__init__(**kwargs)
        self.changePackager(TarAppPackager)

    def preArchive(self):
        # MacBasePackager merges lib/libexec/kf6 into Contents/MacOS/kf6/, but KIO
        # looks for kioworker in Contents/MacOS and Contents/libexec, and the
        # bundler rewrites its dependencies relative to Contents/MacOS. Flatten
        # what is useful into libexec/ (which lands in Contents/MacOS) and drop
        # the rest, so nothing is left in a directory the runtime never searches.
        archive = Path(self.archiveDir())
        kf6 = archive / "lib/libexec/kf6"
        if kf6.is_dir():
            for name in ["kauth", "kcmdesktopfilegenerator.app", "kconfig_compiler_kf6"]:
                target = kf6 / name
                if target.is_dir():
                    utils.rmtree(target)
                elif target.exists():
                    utils.deleteFile(target)
            libexec = archive / "libexec"
            utils.createDir(libexec)
            for entry in sorted(kf6.iterdir()):
                shutil.move(str(entry), str(libexec / entry.name))
            utils.rmtree(kf6)
        return super().preArchive()

    def createPackage(self):
        self.blacklist_file.append(self.blueprintDir() / "blacklist.txt")
        self.blacklist_file.append(self.blueprintDir() / "blacklist_mac.txt")
        self.defines["appname"] = "dolphin"

        # no D-Bus on macOS: KDE's own blueprint does the same ("it only leads to issues")
        self.ignoredPackages.append("libs/dbus")
        # KDE's cached FFmpeg is --enable-nonfree; its plugins are blacklisted above
        self.ignoredPackages.append("libs/ffmpeg")
        self.ignoredPackages.append("kde/kdemultimedia/ffmpegthumbs")

        return super().createPackage()

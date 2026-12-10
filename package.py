# -*- coding: utf-8 -*-

name = "millsaph"

version = "0.1.0"

description = """
MillSaph: OpenFX image effects written in Halide, on the CPU and the GPU (CUDA).
"""

authors = ["romain.pelle"]

variants = [["platform-linux", "build-release"]]

# Nothing at run time but the host and the NVIDIA driver. From the system, to build: the OpenGL
# and X11 headers (mesa-libGL-devel, libX11/Xrandr/Xinerama/Xcursor/Xi-devel). Halide, OpenFX,
# Dear ImGui and GLFW are downloaded into MILLSAPH_THIRD_PARTY_DIR the first time
# (cmake/deps.cmake).
private_build_requires = [
    "cmake-3.19+",
    "gxx-15",
    "zlib",
]

# build.sh's build (rez is optional): tools/rez_build.sh
build_command = "sh {root}/tools/rez_build.sh {install}"

uuid = "repository.%s" % name

custom = {
    "description": description,
    "authors": authors,
    "maintainers": ["romain.pelle"],
    "git": "https://gitlab-ce.mikros.int/mikrosvfx/core/millSaph",
}

with scope("config") as config:
    config.release_packages_path = "/s/apps/packages/cg/nukeOFX"


def pre_build_commands():
    env.MILLSAPH_VERSION = str(this.version)
    env.MILLSAPH_OFX_VERSION = "OFX_Release_1.5.1"
    # MILLSAPH_THIRD_PARTY_DIR: build.sh's (third_party/ in the sources) unless set


def commands():
    env.OFX_PLUGIN_PATH.append("{root}/ofx")
    env.DL_PYTHON_HOOK_PATH.append("{root}/flame")

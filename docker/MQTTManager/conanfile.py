from conan import ConanFile
from conan.tools.cmake import cmake_layout


class CompressorRecipe(ConanFile):
    settings = "os", "compiler", "build_type", "arch"
    generators = "CMakeToolchain", "CMakeDeps"

    def requirements(self):
        self.requires("zlib/1.4", override=True)
        self.requires("openssl/3.5.10", override=True)
        self.requires("paho-mqtt-cpp/1.6.0")
        self.requires("spdlog/1.17.0")
        self.requires("libcurl/8.23.0")
        self.requires("nlohmann_json/3.12.0")
        self.requires("ixwebsocket/12.0.0")
        self.requires("tz/2023c")
        self.requires("date/3.0.5")  # Header-only, for parsing Home Assistant timestamps
        # self.requires("inja/3.4.0")
        self.requires("boost/1.91.0")
        self.requires("protobuf/5.29.6")
        self.requires("sqlite_orm/1.9.1")
        self.requires("stb/cci.20240531")  # Header-only image decoding/resizing for the Nextion image server
        self.requires("prometheus-cpp/1.3.0")  # Metrics registry + text serializer for /prometheus/metrics
        # Testing tools:
        self.requires("gtest/1.18.0")

    def configure(self):
        self.options["boost"].without_stacktrace = False
        self.options["boost"].with_stacktrace_backtrace = True
        self.options["sqlite_orm"].SQLITE_ORM_ENABLE_CXX_17 = True
        self.options["date"].header_only = True
        # Core only: we serve the text exposition from our own HTTP server, so leave out
        # prometheus-cpp's civetweb pull server, its curl push client and zlib compression.
        self.options["prometheus-cpp"].with_pull = False
        self.options["prometheus-cpp"].with_push = False
        self.options["prometheus-cpp"].with_compression = False

    def layout(self):
        cmake_layout(self)

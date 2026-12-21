// swift-tools-version: 5.9
import PackageDescription

let package = Package(
    name: "AmigaEmu",
    platforms: [
        .macOS(.v13)
    ],
    products: [
        .executable(name: "AmigaEmu", targets: ["AmigaEmuApp"])
    ],
    targets: [
        .target(
            name: "AmigaCore",
            path: "core",
            sources: ["src"],
            publicHeadersPath: "include",
            cxxSettings: [
                .headerSearchPath("include"),
                .unsafeFlags(["-std=c++20", "-O2"])
            ],
            linkerSettings: [
                .linkedLibrary("z")
            ]
        ),
        .target(
            name: "AmigaInput",
            dependencies: ["AmigaCore"],
            path: "macos/Input"
        ),
        .executableTarget(
            name: "AmigaEmuApp",
            dependencies: ["AmigaCore", "AmigaInput"],
            path: "macos/Sources",
            exclude: ["Shaders.metal"],
            linkerSettings: [
                .linkedFramework("AppKit"),
                .linkedFramework("AVFoundation"),
                .linkedFramework("GameController"),
                .linkedFramework("IOKit"),
                .linkedFramework("Metal"),
                .linkedFramework("MetalKit"),
                .linkedFramework("CoreMIDI")
            ]
        ),
        .testTarget(
            name: "AmigaEmuTests",
            dependencies: ["AmigaInput", "AmigaCore"],
            path: "tests/swift"
        )
    ],
    cxxLanguageStandard: .cxx20
)

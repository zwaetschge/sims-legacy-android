plugins { id("com.android.application") }

android {
    namespace = "ch.plum.simsrecomp"
    compileSdk = 35
    ndkVersion = "27.3.13750724"
    buildToolsVersion = "35.0.0"

    defaultConfig {
        applicationId = "ch.plum.simsrecomp"
        minSdk = 29
        targetSdk = 35
        versionCode = 1
        versionName = "0.1.0"
        ndk { abiFilters += "arm64-v8a" }
    }

    packaging {
        jniLibs {
            useLegacyPackaging = true
            // Preserve patchelf-patched PT_LOAD alignment on bundled Mesa Turnip on Android 15/16.
            keepDebugSymbols += "**/libvulkan_turnip.so"
        }
    }

    buildTypes {
        getByName("debug") { isDebuggable = true }
        getByName("release") { isMinifyEnabled = false }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
}

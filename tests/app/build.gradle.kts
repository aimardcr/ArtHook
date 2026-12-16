plugins {
    alias(libs.plugins.android.application)
}

android {
    testBuildType = if (providers.gradleProperty("arthookTestRelease").orNull == "true")
        "release" else "debug"
    namespace = "com.ak4ne.arthooktest"
    compileSdk {
        version = release(36)
    }

    defaultConfig {
        applicationId = "com.ak4ne.arthooktest"
        minSdk = 26
        targetSdk = 36
        versionCode = 1
        versionName = "1.0"

        testInstrumentationRunner = "androidx.test.runner.AndroidJUnitRunner"
        externalNativeBuild {
            cmake {
                if (providers.gradleProperty("forceRxTrampolines").orNull == "true") {
                    cppFlags += "-DARTHOOK_FORCE_RX_TRAMPOLINE=1"
                }
            }
        }
    }

    // For a second process ABI on a dual-ABI device, let Package Manager
    // select from a single JNI fixture instead of changing the ABI override.
    val fixtureAbi = providers.gradleProperty("artFixtureAbi").orNull
    defaultConfig.resValue("string", "art_fixture_abi", fixtureAbi ?: "universal")
    fixtureAbi?.let { abi ->
        require(abi in setOf("arm64-v8a", "armeabi-v7a", "x86_64", "x86")) {
            "Unsupported artFixtureAbi: $abi"
        }
        defaultConfig.ndk.abiFilters.add(abi)
        defaultConfig.externalNativeBuild.cmake.targets.add("artbaseline")
        packaging.jniLibs.excludes.add("**/libarthooktest.so")
    }

    buildTypes {
        release {
            isMinifyEnabled = false
            signingConfig = signingConfigs.getByName("debug")
            proguardFiles(
                getDefaultProguardFile("proguard-android-optimize.txt"),
                "proguard-rules.pro"
            )
        }
    }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_11
        targetCompatibility = JavaVersion.VERSION_11
    }
    externalNativeBuild {
        cmake {
            path = file("src/main/cpp/CMakeLists.txt")
            version = "3.22.1"
        }
    }
    buildFeatures {
        viewBinding = true
    }
}

dependencies {
    implementation(libs.appcompat)
    implementation(libs.material)
    implementation(libs.constraintlayout)
    implementation("com.squareup.okhttp3:okhttp:4.12.0")
    implementation("org.jetbrains.kotlin:kotlin-stdlib:1.9.0")
    testImplementation(libs.junit)
    androidTestImplementation(libs.ext.junit)
    androidTestImplementation(libs.espresso.core)
}

plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
}

android {
    namespace = "com.mangalore.app"
    compileSdk = 34
    ndkVersion = "26.3.11579264"

    defaultConfig {
        applicationId = "com.mangalore.app"
        minSdk = 26
        targetSdk = 34
        versionCode = 200
        versionName = "2.0.0"

        ndk {
            // arm64-v8a + armeabi-v7a cover virtually all physical Android phones/tablets (~28 MB APK)
            // Pass -PincludeX86=true to include x86_64 for desktop emulators.
            abiFilters += listOf("arm64-v8a", "armeabi-v7a")
            if (project.hasProperty("includeX86")) {
                abiFilters += "x86_64"
            }
        }

        externalNativeBuild {
            cmake {
                cppFlags += listOf("-std=c++20", "-O3", "-fexceptions", "-frtti")
                arguments += listOf("-DANDROID_STL=c++_shared")
            }
        }
    }

    buildTypes {
        release {
            isMinifyEnabled = false
            proguardFiles(
                getDefaultProguardFile("proguard-android-optimize.txt"),
                "proguard-rules.pro"
            )
            // Sign release builds with debug key automatically if no custom release keystore is provided
            // so GitHub Actions & local builds produce directly sideloadable APKs.
            signingConfig = signingConfigs.getByName("debug")
        }
        debug {
            isMinifyEnabled = false
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    kotlinOptions {
        jvmTarget = "17"
    }

    externalNativeBuild {
        cmake {
            path = file("src/main/cpp/CMakeLists.txt")
            version = "3.22.1"
        }
    }

    packaging {
        jniLibs {
            // Keep libonnxruntime.so extracted on disk so dlopen(nativeLibraryDir + "/libonnxruntime.so") works on all devices
            useLegacyPackaging = true
        }
        resources {
            excludes += setOf("META-INF/AL2.0", "META-INF/LGPL2.1")
        }
    }
}

dependencies {
    implementation("androidx.core:core-ktx:1.13.1")
    implementation("androidx.appcompat:appcompat:1.7.0")
    implementation("androidx.activity:activity-ktx:1.9.2")
    implementation("androidx.media:media:1.7.0")
    implementation("com.google.android.material:material:1.12.0")
    implementation("androidx.webkit:webkit:1.11.0")
    implementation("org.jetbrains.kotlinx:kotlinx-coroutines-android:1.8.1")

    // Official ONNX Runtime Mobile/Android (ORT API v20 -> matches cpp/third_party/onnxruntime_c_api.h)
    implementation("com.microsoft.onnxruntime:onnxruntime-android:1.20.0")
}

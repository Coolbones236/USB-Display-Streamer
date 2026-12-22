plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
}

android {
    namespace = "com.obinyxlabs.usbdisplay"
    compileSdk = 35

    defaultConfig {
        applicationId = "com.obinyxlabs.usbdisplay"
        minSdk = 24
        targetSdk = 35
        versionCode = 3
        versionName = "1.0.0"
    }

    signingConfigs {
        val keystorePath = System.getenv("USB_DISPLAY_KEYSTORE")
            ?.takeIf { it.isNotBlank() }
            ?: System.getenv("KEYSTORE_PATH")?.takeIf { it.isNotBlank() }
        if (!keystorePath.isNullOrBlank()) {
            create("release") {
                storeFile = file(keystorePath)
                storePassword = System.getenv("USB_DISPLAY_KEYSTORE_PASSWORD")
                    ?.takeIf { it.isNotBlank() }
                    ?: System.getenv("KEYSTORE_PASSWORD") ?: ""
                keyAlias = System.getenv("USB_DISPLAY_KEY_ALIAS")
                    ?.takeIf { it.isNotBlank() }
                    ?: System.getenv("KEY_ALIAS") ?: ""
                keyPassword = System.getenv("USB_DISPLAY_KEY_PASSWORD")
                    ?.takeIf { it.isNotBlank() }
                    ?: System.getenv("KEY_PASSWORD") ?: ""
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
            signingConfig = signingConfigs.findByName("release")
        }
    }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
    kotlinOptions { jvmTarget = "17" }
}

dependencies {
    testImplementation("junit:junit:4.13.2")
}

// No runtime third-party dependencies on purpose: platform APIs only.

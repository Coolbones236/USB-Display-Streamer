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
        versionCode = 2
        versionName = "0.2"
    }

    signingConfigs {
        val keystorePath = System.getenv("USB_DISPLAY_KEYSTORE")
        if (!keystorePath.isNullOrBlank()) {
            create("release") {
                storeFile = file(keystorePath)
                storePassword = System.getenv("USB_DISPLAY_KEYSTORE_PASSWORD") ?: ""
                keyAlias = System.getenv("USB_DISPLAY_KEY_ALIAS") ?: ""
                keyPassword = System.getenv("USB_DISPLAY_KEY_PASSWORD") ?: ""
            }
        }
    }

    buildTypes {
        release {
            isMinifyEnabled = false
            signingConfig = signingConfigs.findByName("release")
        }
    }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
    kotlinOptions { jvmTarget = "17" }
}

// No third-party dependencies on purpose: platform APIs only.

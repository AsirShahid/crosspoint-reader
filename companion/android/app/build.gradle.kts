plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
    id("org.jetbrains.kotlin.plugin.compose")
}

android {
    namespace = "dev.asir.crosspointrelay"
    compileSdk = 35

    defaultConfig {
        applicationId = "dev.asir.crosspointrelay"
        // CompanionDeviceService.onDeviceAppeared(AssociationInfo) and the typed GATT write APIs are API 33.
        minSdk = 33
        targetSdk = 35
        versionCode = providers.environmentVariable("RELAY_VERSION_CODE").getOrElse("1").toInt()
        versionName = providers.environmentVariable("RELAY_VERSION_NAME").getOrElse("0.1.0")
    }

    // Release signing comes from the builder (keystore outside the repository).
    val storePath = providers.environmentVariable("RELAY_SIGNING_STORE").orNull
    if (!storePath.isNullOrBlank()) signingConfigs {
        create("release") {
            storeFile = file(storePath)
            storePassword = providers.environmentVariable("RELAY_SIGNING_PASSWORD").get()
            keyAlias = "crosspoint-relay"
            keyPassword = storePassword
        }
    }

    buildTypes {
        release {
            isMinifyEnabled = false
            if (!storePath.isNullOrBlank()) signingConfig = signingConfigs.getByName("release")
        }
    }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
    kotlinOptions {
        jvmTarget = "17"
    }
    buildFeatures {
        compose = true
        buildConfig = true
    }
    testOptions {
        unitTests {
            // Robolectric renders the screens for ScreenshotTest and needs the merged resources.
            isIncludeAndroidResources = true
            all {
                // Makes ScreenshotTest write its PNGs instead of only comparing against saved ones.
                it.systemProperty("roborazzi.test.record", "true")
                it.maxHeapSize = "3g"
            }
        }
    }
}

dependencies {
    val composeBom = platform("androidx.compose:compose-bom:2025.05.01")
    implementation(composeBom)
    implementation("androidx.core:core-ktx:1.16.0")
    implementation("androidx.activity:activity-compose:1.10.1")
    implementation("androidx.lifecycle:lifecycle-runtime-compose:2.9.0")
    implementation("androidx.compose.ui:ui")
    implementation("androidx.compose.material3:material3")
    implementation("androidx.compose.material:material-icons-core")
    implementation("org.jetbrains.kotlinx:kotlinx-coroutines-android:1.10.2")
    testImplementation("junit:junit:4.13.2")
    // android.jar's org.json is a stub in JVM unit tests; the real one lets BookPlanTest run.
    testImplementation("org.json:json:20250107")
    // ScreenshotTest: the screens rendered to PNG on the JVM, no device needed.
    testImplementation("org.robolectric:robolectric:4.15.1")
    testImplementation("io.github.takahirom.roborazzi:roborazzi:1.46.1")
    testImplementation("io.github.takahirom.roborazzi:roborazzi-compose:1.46.1")
    testImplementation("androidx.test:core:1.6.1")
    testImplementation("androidx.compose.ui:ui-test-junit4")
}

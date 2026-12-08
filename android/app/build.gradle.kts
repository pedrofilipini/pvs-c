import java.util.Properties
import org.jetbrains.kotlin.gradle.dsl.JvmTarget

plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
    id("org.jetbrains.kotlin.plugin.compose")
}

android {
    namespace = "org.pvsc.solar"
    compileSdk = 36

    defaultConfig {
        applicationId = "org.pvsc.solar"
        minSdk = 26          // Android 8.0
        targetSdk = 36
        versionCode = 10
        versionName = "0.5.2"
    }

    // Release signing: the key stays outside the repo. Build a signed release with
    //   gradlew assembleRelease -PsolarSigning=C:/path/to/solar-release.properties
    // (storeFile, storePassword, keyAlias, keyPassword). Without it the release APK is unsigned.
    val signingProps = (findProperty("solarSigning") as String?)?.let { path ->
        Properties().apply { file(path).inputStream().use { load(it) } }
    }
    if (signingProps != null) {
        signingConfigs {
            create("release") {
                storeFile = file(signingProps.getProperty("storeFile"))
                storePassword = signingProps.getProperty("storePassword")
                keyAlias = signingProps.getProperty("keyAlias")
                keyPassword = signingProps.getProperty("keyPassword")
            }
        }
    }

    buildTypes {
        release {
            if (signingProps != null) signingConfig = signingConfigs.getByName("release")
            isMinifyEnabled = true
            isShrinkResources = true
            proguardFiles(getDefaultProguardFile("proguard-android-optimize.txt"), "proguard-rules.pro")
        }
    }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
    buildFeatures { compose = true }
    testOptions {
        unitTests.isIncludeAndroidResources = true
        unitTests.all {
            // screenshots are written only when asked: -Droborazzi.test.record=true (README.md)
            it.systemProperty("roborazzi.test.record", System.getProperty("roborazzi.test.record") ?: "false")
            it.systemProperty("roborazzi.record.filePathStrategy", "relativePathFromCurrentDirectory")
        }
    }
}

kotlin {
    compilerOptions { jvmTarget.set(JvmTarget.JVM_17) }
}

dependencies {
    val composeBom = platform("androidx.compose:compose-bom:2025.10.01")
    implementation(composeBom)
    implementation("androidx.core:core-ktx:1.17.0")
    implementation("androidx.activity:activity-compose:1.11.0")
    implementation("androidx.lifecycle:lifecycle-viewmodel-compose:2.9.4")
    implementation("androidx.lifecycle:lifecycle-runtime-compose:2.9.4")
    implementation("androidx.compose.ui:ui")
    implementation("androidx.compose.foundation:foundation")
    implementation("androidx.compose.material3:material3")
    implementation("androidx.compose.material:material-icons-core")
    // home-screen widgets (Glance) and their 15-minute updates (WorkManager)
    implementation("androidx.glance:glance-appwidget:1.1.1")
    implementation("androidx.work:work-runtime-ktx:2.10.5")
    // remote access: WireGuard in Go (pvs-c/remote/mobile), built with gomobile (README.md)
    implementation(files("libs/solar-remote.aar"))

    // org.json is part of Android, but only as a stub in plain JVM unit tests
    testImplementation("junit:junit:4.13.2")
    testImplementation("org.json:json:20250517")
    // screenshots of the screens from the test data, without a phone (see README.md)
    testImplementation("org.robolectric:robolectric:4.18.1")
    testImplementation("io.github.takahirom.roborazzi:roborazzi:1.81.0")
    testImplementation("io.github.takahirom.roborazzi:roborazzi-compose:1.81.0")
    testImplementation(composeBom)
    testImplementation("androidx.compose.ui:ui-test-junit4")
    debugImplementation("androidx.compose.ui:ui-test-manifest")
}


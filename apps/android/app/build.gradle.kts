buildscript {
    // The plugins' own dependencies, in buildscript-gradle.lockfile.
    configurations.classpath { resolutionStrategy.activateDependencyLocking() }
}

plugins {
    alias(libs.plugins.android.application)
    alias(libs.plugins.kotlin.compose)
}

// Built by scripts/android-native-libs.sh, never by Gradle (ADR 0031).
val nativeLibs = layout.buildDirectory.dir("native")
val phoneAbi = "arm64-v8a"
val emulatorAbi = "x86_64" // CI's emulator; debug builds only

android {
    namespace = "io.github.rcusstackwalker.fastecu"
    compileSdk {
        version = release(37) { minorApiLevel = 2 }
    }
    ndkVersion = "29.0.14206865" // strips the libraries; scripts/android-native-libs.sh builds with it

    defaultConfig {
        applicationId = "io.github.rcusstackwalker.fastecu"
        minSdk = 29
        targetSdk = 37
        versionCode = 1
        versionName = "0.1"
        testInstrumentationRunner = "androidx.test.runner.AndroidJUnitRunner"
        ndk { abiFilters += phoneAbi }
    }

    buildTypes {
        debug {
            ndk { abiFilters += emulatorAbi }
        }
    }

    buildFeatures {
        compose = true
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    // Made-up ROMs for the JVM and emulator tests.
    sourceSets {
        named("testDebug") { kotlin.directories += "src/sharedTest/kotlin" }
        named("androidTest") { kotlin.directories += "src/sharedTest/kotlin" }
    }

    lint {
        warningsAsErrors = true
        // These fail when someone else publishes a release, not when this code changes.
        disable += setOf("AndroidGradlePluginVersion", "GradleDependency", "NewerVersionAvailable", "OldTargetApi")
        disable += "ChromeOsAbiSupport" // phones only
    }
}

kotlin {
    compilerOptions {
        allWarningsAsErrors = true
    }
}

dependencies {
    implementation(platform(libs.compose.bom))
    implementation(libs.compose.material3)
    implementation(libs.activity.compose)
    implementation(libs.kotlinx.coroutines)

    testImplementation(libs.junit)

    androidTestImplementation(platform(libs.compose.bom))
    androidTestImplementation(libs.compose.ui.test.junit4)
    androidTestImplementation(libs.androidx.junit)
    androidTestImplementation(libs.androidx.runner)
    androidTestImplementation(libs.androidx.espresso.intents)
    debugImplementation(libs.compose.ui.test.manifest)
}

/** Copies the libraries of [abis] into a directory laid out as the APK needs it. */
abstract class CollectNativeLibs : DefaultTask() {
    @get:Input
    abstract val abis: ListProperty<String>

    @get:Internal
    abstract val source: DirectoryProperty

    @get:InputFiles
    @get:PathSensitive(PathSensitivity.RELATIVE)
    val libraries = source.zip(abis) { dir, names -> names.map { dir.file("$it/libfastecu_jni.so") } }

    @get:OutputDirectory
    abstract val output: DirectoryProperty

    @TaskAction
    fun collect() {
        val out = output.get().asFile
        out.deleteRecursively()
        abis.get().forEach { abi ->
            val library = source.get().file("$abi/libfastecu_jni.so").asFile
            if (!library.exists()) {
                throw GradleException("$library is missing. Run: scripts/android-native-libs.sh $abi")
            }
            library.copyTo(out.resolve("$abi/${library.name}"))
        }
    }
}

// Exact versions of everything resolved, in gradle.lockfile.
dependencyLocking { lockAllConfigurations() }

androidComponents {
    onVariants { variant ->
        val name = variant.name.replaceFirstChar(Char::uppercase)
        val collect = tasks.register<CollectNativeLibs>("collect${name}NativeLibs") {
            group = "build"
            description = "Collects the core library for the ${variant.name} APK."
            abis = if (variant.buildType == "debug") listOf(phoneAbi, emulatorAbi) else listOf(phoneAbi)
            source = nativeLibs
        }
        variant.sources.jniLibs?.addGeneratedSourceDirectory(collect, CollectNativeLibs::output)
    }
}

tasks.withType<Test>().configureEach {
    val host = nativeLibs.map { it.dir("host") }
    doFirst {
        if (host.get().asFileTree.isEmpty) {
            throw GradleException("The core library is missing. Run: scripts/android-native-libs.sh host")
        }
    }
    inputs.files(host).withPropertyName("hostLibrary").withPathSensitivity(PathSensitivity.RELATIVE)
    // The JVM reports misuse of JNI to its own log; any report fails the build.
    val jniLog = temporaryDir.resolve("jni.log")
    jvmArgs(
        "-Xcheck:jni",
        "--enable-native-access=ALL-UNNAMED",
        "-XX:+UnlockDiagnosticVMOptions",
        "-XX:+LogVMOutput",
        "-XX:LogFile=$jniLog",
    )
    doLast {
        val reports = jniLog.readLines().filter { "WARNING" in it || "FATAL ERROR" in it }
        if (reports.isNotEmpty()) {
            throw GradleException("JNI misuse, see $jniLog:\n" + reports.distinct().take(10).joinToString("\n"))
        }
    }
    systemProperty("java.library.path", host.get().asFile.path)
    systemProperty("simulator", host.get().file("colt_simulator").asFile.path)
}

buildscript {
    // The plugins' own dependencies, in buildscript-gradle.lockfile.
    configurations.classpath { resolutionStrategy.activateDependencyLocking() }
}

plugins {
    alias(libs.plugins.android.application) apply false
    alias(libs.plugins.kotlin.compose) apply false
}

allprojects {
    // Exact versions of everything resolved, in each project's gradle.lockfile.
    dependencyLocking { lockAllConfigurations() }
}

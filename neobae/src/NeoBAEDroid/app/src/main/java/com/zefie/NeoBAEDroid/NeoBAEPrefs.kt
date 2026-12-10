package com.zefie.NeoBAEDroid

import android.content.Context
import androidx.compose.runtime.mutableStateOf

/**
 * Shared preferences keys, extension lists, and process-wide playback knobs.
 * Formerly HomeFragment.companion.
 */
object NeoBAEPrefs {
    val BUILT_IN_REVERB_OPTIONS = listOf(
        "None", "Igor's Closet", "Igor's Garage", "Igor's Acoustic Lab",
        "Igor's Cavern", "Igor's Dungeon", "Small Reflections",
        "Early Reflections", "Basement", "Banquet Hall", "Catacombs",
        "Neo Room", "Neo Hall", "Neo Cavern", "Neo Dungeon", "Neo Nokia", "MobileBAE", "Neo Tap Delay"
    )

    val CUSTOM_REVERB_TYPE: Int
        get() = BUILT_IN_REVERB_OPTIONS.size + 1

    // Default to the 2nd option ("NeoBAE S Curve" in the UI)
    val velocityCurve = mutableStateOf(0)
    // Fix Pan LFO DC bias (on by default)
    val fixPanLfoBias = mutableStateOf(true)
    // Classic chorus ordering (off by default)
    val classicChorus = mutableStateOf(false)
    // Engine (device emulation) mode: Mixer.ENGINE_MODE_STANDARD, _WEBTV or _NOKIA_S40.
    // Picking one sets its velocity curve and reverb (both changeable); the
    // mixer opens at the mode's rate and interpolation (there is no rate setting).
    val engineMode = mutableStateOf(0)

    const val KEY_ENGINE_MODE = "engine_mode"
    const val KEY_MODE_POLYPHONY = "mode_polyphony"
    // MIDI voice cap while WebTV / Nokia S40 is on (0 = mode default); picking
    // a mode resets it to that mode's default.
    val modePolyphony = mutableStateOf(0)
    val MODE_POLYPHONY_OPTIONS = listOf(4, 8, 12, 16, 20, 24, 32, 48, 64)
    val ENGINE_MODE_NAMES = listOf("Standard", "WebTV", "Nokia S40")

    /** Saved engine mode; migrates the old "webtv_mode" checkbox. */
    fun loadEngineMode(prefs: android.content.SharedPreferences): Int {
        val mode = if (prefs.contains(KEY_ENGINE_MODE)) prefs.getInt(KEY_ENGINE_MODE, 0)
            else if (prefs.getBoolean("webtv_mode", false)) com.zefie.NeoBAE.Mixer.ENGINE_MODE_WEBTV
            else com.zefie.NeoBAE.Mixer.ENGINE_MODE_STANDARD
        return if (runCatching { com.zefie.NeoBAE.Mixer.isEngineModeAvailable(mode) }.getOrDefault(false)) mode
            else com.zefie.NeoBAE.Mixer.ENGINE_MODE_STANDARD
    }

    /** {rateHz, interpolation, velocityCurve, defaultReverb (-1 = keep)} a mode starts with. */
    fun engineModeSettings(mode: Int = engineMode.value): IntArray? =
        runCatching { com.zefie.NeoBAE.Mixer.getEngineModeSettings(mode) }.getOrNull()

    fun engineRate(mode: Int = engineMode.value): Int = engineModeSettings(mode)?.get(0) ?: 44100
    fun engineTerp(mode: Int = engineMode.value): Int = engineModeSettings(mode)?.get(1) ?: 2
    fun engineDefaultPolyphony(mode: Int = engineMode.value): Int = engineModeSettings(mode)?.getOrNull(4) ?: 0

    /** Applies the engine mode and its voice cap to the current mixer. */
    fun applyEngineMode(mode: Int = engineMode.value, polyphony: Int = modePolyphony.value) {
        com.zefie.NeoBAE.Mixer.setEngineMode(mode) // resets the cap to the mode default
        if (mode != com.zefie.NeoBAE.Mixer.ENGINE_MODE_STANDARD && polyphony > 0)
            com.zefie.NeoBAE.Mixer.setEngineModePolyphony(polyphony)
    }
    // Native DLS compatibility mode (disables MobileBAE quirks, off by default)
    val dlsCompatibilityMode = mutableStateOf(true) /* default on for new installs */
    // Optional whole-song peak normalize via MIDI+patch estimate (off by default)
    val normalizePlayback = mutableStateOf(false)

    const val PREF_NAME = "NeoBAE_prefs"
    const val KEY_ENABLE_AUDIO_FILES = "enable_audio_files"
    const val KEY_ENABLED_EXTENSIONS = "enabled_extensions"
    const val KEY_HOME_SORT_MODE = "home_sort_mode"
    const val KEY_SEARCH_SORT_MODE = "search_sort_mode"

    // Valid music file extensions
    val AUDIO_EXTENSIONS = listOf("wav", "ogg", "opus", "flac", "au", "mp2", "mp3", "aif", "aiff", "adp", "qoa", "adx", "asf", "wma")
    val SONG_EXTENSIONS = listOf("mid", "midi", "kar", "rmf", "zmf", "xmf", "mxmf", "rmi", "seq", "re", "mthc", "imy", "emy", "rng", "rtx", "ott")

    // Valid sound bank file extensions
    val BANK_EXTENSIONS = setOf("sf2", "hsb", "zsb", "sf3", "sfo", "dls")

    // Get appropriate music extensions based on build type
    fun getMusicExtensions(context: Context): Set<String> {
        val base = SONG_EXTENSIONS.toSet()
        val supported = base + AUDIO_EXTENSIONS
        val prefs = context.getSharedPreferences(PREF_NAME, Context.MODE_PRIVATE)
        val saved = prefs.getStringSet(KEY_ENABLED_EXTENSIONS, null)
        if (saved != null) {
            return saved.map { it.lowercase() }.toSet().intersect(supported)
        }

        // Backwards-compat: fall back to the old audio toggle if the per-extension
        // list hasn't been set yet.
        val enableAudio = prefs.getBoolean(KEY_ENABLE_AUDIO_FILES, true)
        return if (enableAudio) base + AUDIO_EXTENSIONS else base
    }

    fun getSupportedExtensionsForSettings(context: Context): List<String> {
        val base = SONG_EXTENSIONS
        return (base + AUDIO_EXTENSIONS).distinct()
    }

    fun isSoundExtension(extension: String): Boolean {
        return AUDIO_EXTENSIONS.contains(extension.lowercase())
    }
}


/** Package aliases for call sites that used the old private top-level names. */
internal val BUILT_IN_REVERB_OPTIONS get() = NeoBAEPrefs.BUILT_IN_REVERB_OPTIONS
internal val CUSTOM_REVERB_TYPE get() = NeoBAEPrefs.CUSTOM_REVERB_TYPE

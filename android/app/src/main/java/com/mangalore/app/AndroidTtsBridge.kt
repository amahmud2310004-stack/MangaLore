package com.mangalore.app

import android.content.Context
import android.os.Bundle
import android.speech.tts.TextToSpeech
import android.speech.tts.UtteranceProgressListener
import android.speech.tts.Voice
import java.io.File
import java.util.Locale
import java.util.UUID
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit

/**
 * Built-in offline Android TextToSpeech -> WAV synthesizer.
 * Lets MangaLore speak every manga line immediately on first launch with zero downloads,
 * routing real WAV audio through the Studio Web Audio Engine (hall reverb + SFX + auto-ducking OST).
 * Automatically upgrades to Kokoro-82M INT8 neural anime dubs once downloaded in Model Manager.
 */
object AndroidTtsBridge {
    private val synthLock = Any()
    private val initLatch = CountDownLatch(1)
    @Volatile private var initialized = false
    @Volatile private var ready = false
    private var tts: TextToSpeech? = null
    private var maleVoices: List<Voice> = emptyList()
    private var femaleVoices: List<Voice> = emptyList()
    private val pending = ConcurrentHashMap<String, CountDownLatch>()
    private val outcomes = ConcurrentHashMap<String, Boolean>()

    fun init(context: Context) {
        if (initialized) return
        synchronized(this) {
            if (initialized) return
            initialized = true
            tts = TextToSpeech(context.applicationContext) { status ->
                if (status == TextToSpeech.SUCCESS) {
                    tts?.let { engine ->
                        engine.language = Locale.US
                        engine.setOnUtteranceProgressListener(object : UtteranceProgressListener() {
                            override fun onStart(utteranceId: String?) {}
                            override fun onDone(utteranceId: String?) {
                                if (utteranceId != null) {
                                    outcomes[utteranceId] = true
                                    pending.remove(utteranceId)?.countDown()
                                }
                            }
                            @Deprecated("Deprecated in Java")
                            override fun onError(utteranceId: String?) {
                                if (utteranceId != null) {
                                    outcomes[utteranceId] = false
                                    pending.remove(utteranceId)?.countDown()
                                }
                            }
                            override fun onError(utteranceId: String?, errorCode: Int) {
                                if (utteranceId != null) {
                                    outcomes[utteranceId] = false
                                    pending.remove(utteranceId)?.countDown()
                                }
                            }
                        })
                        classifyVoices(engine)
                        ready = true
                    }
                }
                initLatch.countDown()
            }
        }
    }

    private fun classifyVoices(engine: TextToSpeech) {
        try {
            val en = engine.voices
                ?.filter { it.locale.language == "en" && !it.isNetworkConnectionRequired }
                .orEmpty()
            val m = mutableListOf<Voice>()
            val f = mutableListOf<Voice>()
            for (v in en) {
                val n = v.name.lowercase(Locale.ROOT)
                when {
                    n.contains("-iom-") || n.contains("-iol-") || n.contains("-tpd-") || n.contains("male") -> m.add(v)
                    n.contains("-iob-") || n.contains("-iog-") || n.contains("-sfg-") || n.contains("-tpf-") || n.contains("female") -> f.add(v)
                }
            }
            maleVoices = m
            femaleVoices = f
        } catch (_: Throwable) {}
    }

    fun synthesizeToWav(
        text: String,
        gender: String,
        ageGroup: String,
        emotion: String,
        intensity: Double,
        outWavPath: String
    ): Boolean {
        if (text.isBlank()) return false
        initLatch.await(4, TimeUnit.SECONDS)
        val engine = tts ?: return false
        if (!ready) return false

        return synchronized(synthLock) {
            try {
                // Distinct pitch & speech rate mapping for character gender, age, and anime emotion
                var pitch = when (gender.lowercase(Locale.ROOT)) {
                    "female" -> 1.18f
                    "male" -> 0.86f
                    else -> 1.0f
                }
                when (ageGroup.lowercase(Locale.ROOT)) {
                    "child" -> pitch += 0.14f
                    "elder" -> pitch -= 0.12f
                    "teen" -> pitch += if (gender == "male") 0.06f else 0.04f
                }
                val k = intensity.coerceIn(0.0, 1.0).toFloat()
                val emo = emotion.lowercase(Locale.ROOT)
                var rate = 1.04f
                when {
                    emo.contains("furious") || emo.contains("angry") || emo.contains("rage") -> {
                        rate = 1.10f + 0.08f * k; pitch += 0.06f
                    }
                    emo.contains("panic") || emo.contains("shock") || emo.contains("fear") -> {
                        rate = 1.12f + 0.08f * k; pitch += 0.10f
                    }
                    emo.contains("excit") || emo.contains("happy") || emo.contains("cheer") -> {
                        rate = 1.08f + 0.06f * k; pitch += 0.07f
                    }
                    emo.contains("sad") || emo.contains("tender") || emo.contains("gentle") -> {
                        rate = 0.92f - 0.05f * k; pitch -= 0.05f
                    }
                    emo.contains("menac") || emo.contains("ominous") || emo.contains("serious") -> {
                        rate = 0.94f; pitch -= 0.08f
                    }
                }

                // Pick native voice matching gender when multiple offline voices exist
                val pool = if (gender == "female") femaleVoices else if (gender == "male") maleVoices else emptyList()
                if (pool.isNotEmpty()) {
                    try { engine.voice = pool.first() } catch (_: Throwable) {}
                }
                engine.setPitch(pitch.coerceIn(0.65f, 1.45f))
                engine.setSpeechRate(rate.coerceIn(0.75f, 1.35f))

                val outFile = File(outWavPath)
                outFile.parentFile?.mkdirs()
                val tmpFile = File("$outWavPath.tmp")
                if (tmpFile.exists()) tmpFile.delete()

                val uttId = "ml_" + UUID.randomUUID().toString()
                val latch = CountDownLatch(1)
                pending[uttId] = latch
                val params = Bundle()
                val res = engine.synthesizeToFile(text, params, tmpFile, uttId)
                if (res != TextToSpeech.SUCCESS) {
                    pending.remove(uttId)
                    return false
                }
                val finished = latch.await(15, TimeUnit.SECONDS)
                pending.remove(uttId)
                val ok = finished && (outcomes.remove(uttId) == true) && tmpFile.exists() && tmpFile.length() > 44
                if (ok) {
                    if (outFile.exists()) outFile.delete()
                    tmpFile.renameTo(outFile)
                } else {
                    tmpFile.delete()
                }
                ok
            } catch (_: Throwable) {
                false
            }
        }
    }

    fun shutdown() {
        try {
            tts?.stop()
            tts?.shutdown()
        } catch (_: Throwable) {}
        tts = null
        ready = false
    }
}

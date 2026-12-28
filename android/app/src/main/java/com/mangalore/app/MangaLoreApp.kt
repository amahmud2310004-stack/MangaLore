package com.mangalore.app

import android.app.Application

class MangaLoreApp : Application() {
    lateinit var modelManager: ModelManager
        private set

    override fun onCreate() {
        super.onCreate()
        AndroidTtsBridge.init(this)
        modelManager = ModelManager(this)
        NativeEngine.attachModelManager(modelManager)
    }
}

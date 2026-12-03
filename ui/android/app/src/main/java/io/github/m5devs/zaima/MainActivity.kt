package io.github.m5devs.zaima

import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.viewModels
import io.github.m5devs.zaima.ui.theme.ZaimaTheme

class MainActivity : ComponentActivity() {
    private val viewModel: ZaimaViewModel by viewModels { ZaimaViewModel.Factory(application) }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge()
        setContent {
            ZaimaTheme {
                ZaimaApp(viewModel)
            }
        }
    }
}

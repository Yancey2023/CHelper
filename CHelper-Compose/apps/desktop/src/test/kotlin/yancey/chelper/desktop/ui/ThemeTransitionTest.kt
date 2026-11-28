package yancey.chelper.desktop.ui

import androidx.compose.runtime.SideEffect
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.test.junit4.v2.createComposeRule
import kotlin.test.assertEquals
import kotlin.test.assertNotEquals
import kotlin.test.assertSame
import org.junit.Rule
import org.junit.Test
import yancey.chelper.ui.designsystem.CHelperTheme

class ThemeTransitionTest {
    @get:Rule
    val compose = createComposeRule()

    @Test
    fun immediatePaletteSeedsTheNextAnimatedChangeWithoutReplacingContent() {
        val theme = mutableStateOf(CHelperTheme.Theme.Light)
        val animateColors = mutableStateOf(false)
        var renderedBackground = Color.Unspecified
        var contentIdentity: Any? = null
        compose.setContent {
            CHelperTheme(theme.value, null, animateColorChanges = animateColors.value) {
                val background = CHelperTheme.colors.background
                val identity = remember { Any() }
                SideEffect {
                    renderedBackground = background
                    contentIdentity = identity
                }
            }
        }
        val light = compose.runOnIdle { renderedBackground }
        val identity = compose.runOnIdle { checkNotNull(contentIdentity) }
        val dark = Color(0xFF1E1F22)
        compose.mainClock.autoAdvance = false

        compose.runOnIdle { theme.value = CHelperTheme.Theme.Dark }
        compose.mainClock.advanceTimeByFrame()
        compose.runOnIdle {
            assertEquals(dark, renderedBackground)
            assertSame(identity, contentIdentity)
            animateColors.value = true
            theme.value = CHelperTheme.Theme.Light
        }
        compose.mainClock.advanceTimeByFrame()
        compose.runOnIdle { assertEquals(dark, renderedBackground) }

        compose.mainClock.advanceTimeBy(320)
        compose.runOnIdle {
            assertNotEquals(dark, renderedBackground)
            assertNotEquals(light, renderedBackground)
        }

        compose.mainClock.advanceTimeBy(350)
        compose.runOnIdle {
            assertEquals(light, renderedBackground)
            assertSame(identity, contentIdentity)
        }
    }
}

/**
 * It is part of CHelper. CHelper is a command helper for Minecraft Bedrock Edition.
 * Copyright (C) 2026  Yancey
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

package yancey.chelper.ui.designsystem

import androidx.compose.animation.animateColor
import androidx.compose.animation.core.MutableTransitionState
import androidx.compose.animation.core.Transition
import androidx.compose.animation.core.TweenSpec
import androidx.compose.animation.core.rememberTransition
import androidx.compose.foundation.IndicationNodeFactory
import androidx.compose.foundation.LocalIndication
import androidx.compose.foundation.interaction.InteractionSource
import androidx.compose.foundation.text.selection.LocalTextSelectionColors
import androidx.compose.foundation.text.selection.TextSelectionColors
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.Immutable
import androidx.compose.runtime.SideEffect
import androidx.compose.runtime.compositionLocalOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ImageBitmap

private val LightColorPalette =
    CHelperColors(
        mainColor = Color(0xFFEA5947),
        mainColorSecondary = Color(0x6AEA5947),
        background = Color(0xFFF3F3F3),
        backgroundComponent = Color(0xAAFFFFFF),
        backgroundComponentNoTranslate = Color(0xFFFDFDFD),
        textMain = Color(0xFF000000),
        textBond = Color(0xFF000000),
        textSecondary = Color(0xFF444444),
        textHint = Color(0xFF444444),
        textErrorReason = Color(0xFFCC4444),
        underlineErrorReason = Color(0xFFCC4444),
        line = Color(0xFFF3F3F3),
        iconMain = Color(0xFF444444),
        scrollBar = Color(0x99444444),
    )

private val DarkColorPalette =
    CHelperColors(
        mainColor = Color(0xFFEA5947),
        mainColorSecondary = Color(0x6AEA5947),
        background = Color(0xFF1E1F22),
        backgroundComponent = Color(0xAA2b2d30),
        backgroundComponentNoTranslate = Color(0xFF282A2D),
        textMain = Color(0xFFDDDDDD),
        textBond = Color(0xFFFFFFFF),
        textSecondary = Color(0xFFAAAAAA),
        textHint = Color(0xFFAAAAAA),
        textErrorReason = Color(0xFFCC4444),
        underlineErrorReason = Color(0xFFCC4444),
        line = Color(0xFF222222),
        iconMain = Color(0xFFAAAAAA),
        scrollBar = Color(0x99969696),
    )

private val LocalTheme = compositionLocalOf { CHelperTheme.Theme.Light }

private val LocalCHelperColors = compositionLocalOf { LightColorPalette }

private val LocalBackground = compositionLocalOf<ImageBitmap?> { null }

/** Keep the project's buttons and clickable icons free of default press/hover overlays. */
private object NoIndication : IndicationNodeFactory {
    override fun create(interactionSource: InteractionSource): Modifier.Node = NoIndicationNode()

    override fun equals(other: Any?) = other === this

    override fun hashCode() = -1

    private class NoIndicationNode : Modifier.Node()
}

object CHelperTheme {
    val theme: Theme
        @Composable get() = LocalTheme.current

    val colors: CHelperColors
        @Composable get() = LocalCHelperColors.current

    val backgroundBitmap: ImageBitmap?
        @Composable get() = LocalBackground.current

    /**
     * 将设置中的主题 id 映射为 Compose 主题
     *
     * @param themeId 设置中保存的主题 id
     * @param isSystemDarkMode 系统当前是否处于夜间模式，跟随系统时使用
     */
    fun themeOf(themeId: String, isSystemDarkMode: Boolean): Theme =
        when (themeId) {
            "MODE_NIGHT_NO" -> Theme.Light
            "MODE_NIGHT_YES" -> Theme.Dark
            else -> if (isSystemDarkMode) Theme.Dark else Theme.Light
        }

    enum class Theme {
        Light,
        Dark,
    }
}

@Immutable
data class CHelperColors(
    val mainColor: Color,
    val mainColorSecondary: Color,
    val background: Color,
    val backgroundComponent: Color,
    val backgroundComponentNoTranslate: Color,
    val textMain: Color,
    val textBond: Color,
    val textSecondary: Color,
    val textHint: Color,
    val textErrorReason: Color,
    val underlineErrorReason: Color,
    val line: Color,
    val iconMain: Color,
    val scrollBar: Color,
)

private val ColorTransitionSpec = TweenSpec<Color>(600)

@Composable
private fun Transition<CHelperColors>.paletteColor(
    label: String,
    select: (CHelperColors) -> Color,
): Color = animateColor(transitionSpec = { ColorTransitionSpec }, label = label) { select(it) }.value

@Composable
private fun animatedPalette(initialColors: CHelperColors, targetColors: CHelperColors): CHelperColors {
    val state = remember { MutableTransitionState(initialColors) }
    state.targetState = targetColors
    val transition = rememberTransition(state, label = "Theme colors")
    return CHelperColors(
        mainColor = transition.paletteColor("mainColor", CHelperColors::mainColor),
        mainColorSecondary = transition.paletteColor("mainColorSecondary", CHelperColors::mainColorSecondary),
        background = transition.paletteColor("background", CHelperColors::background),
        backgroundComponent = transition.paletteColor("backgroundComponent", CHelperColors::backgroundComponent),
        backgroundComponentNoTranslate = transition.paletteColor(
            "backgroundComponentNoTranslate", CHelperColors::backgroundComponentNoTranslate
        ),
        textMain = transition.paletteColor("textMain", CHelperColors::textMain),
        textBond = transition.paletteColor("textBond", CHelperColors::textBond),
        textSecondary = transition.paletteColor("textSecondary", CHelperColors::textSecondary),
        textHint = transition.paletteColor("textHint", CHelperColors::textHint),
        textErrorReason = transition.paletteColor("textErrorReason", CHelperColors::textErrorReason),
        underlineErrorReason = transition.paletteColor("underlineErrorReason", CHelperColors::underlineErrorReason),
        line = transition.paletteColor("line", CHelperColors::line),
        iconMain = transition.paletteColor("iconMain", CHelperColors::iconMain),
        scrollBar = transition.paletteColor("scrollBar", CHelperColors::scrollBar),
    )
}

@Composable
fun CHelperTheme(
    theme: CHelperTheme.Theme,
    backgroundBitmap: ImageBitmap?,
    screenAlphaOverride: Float = 1.0f,
    animateColorChanges: Boolean = true,
    content: @Composable () -> Unit,
) {
    val palette =
        when (theme) {
            CHelperTheme.Theme.Light -> LightColorPalette
            CHelperTheme.Theme.Dark -> DarkColorPalette
        }
    val targetColors = remember(palette, screenAlphaOverride) {
        palette.copy(
            background = palette.background.copy(alpha = palette.background.alpha * screenAlphaOverride),
            backgroundComponent = palette.backgroundComponent.copy(
                alpha = palette.backgroundComponent.alpha * screenAlphaOverride
            ),
            backgroundComponentNoTranslate = palette.backgroundComponentNoTranslate.copy(
                alpha = palette.backgroundComponentNoTranslate.alpha * screenAlphaOverride
            ),
        )
    }

    val lastImmediateColors = remember { mutableStateOf(targetColors) }
    val colors =
        if (animateColorChanges) {
            animatedPalette(lastImmediateColors.value, targetColors)
        } else {
            // Seed the next manual transition even though this update has no animation.
            SideEffect { lastImmediateColors.value = targetColors }
            targetColors
        }
    val textSelectionColors =
        TextSelectionColors(
            handleColor = colors.mainColor,
            backgroundColor = colors.mainColorSecondary,
        )
    CompositionLocalProvider(
        LocalTheme provides theme,
        LocalCHelperColors provides colors,
        LocalBackground provides backgroundBitmap,
        LocalTextSelectionColors provides textSelectionColors,
        LocalIndication provides NoIndication,
    ) {
        content()
    }
}

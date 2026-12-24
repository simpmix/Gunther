package com.gunther.ps4emu.ui.theme

import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.graphics.vector.path
import androidx.compose.ui.unit.dp

// Lightweight inline Material vector glyphs replacing the ~16 MB material-icons-extended artifact.
object GuntherIcons {
    private fun vec(name: String, block: ImageVector.Builder.() -> Unit): ImageVector =
        ImageVector.Builder(
            name = name,
            defaultWidth = 24.dp,
            defaultHeight = 24.dp,
            viewportWidth = 24f,
            viewportHeight = 24f
        ).apply(block).build()

    val FolderOpen: ImageVector by lazy {
        vec("FolderOpen") {
            path(fill = SolidColor(Color.White)) {
                moveTo(20f, 6f); horizontalLineToRelative(-8f); lineToRelative(-2f, -2f); horizontalLineTo(4f)
                curveTo(2.9f, 4f, 2f, 4.9f, 2f, 6f); verticalLineToRelative(12f)
                curveTo(2f, 19.1f, 2.9f, 20f, 4f, 20f); horizontalLineToRelative(16f)
                curveToRelative(1.1f, 0f, 2f, -0.9f, 2f, -2f); verticalLineTo(8f)
                curveToRelative(0f, -1.1f, -0.9f, -2f, -2f, -2f); close()
                moveTo(20f, 18f); horizontalLineTo(4f); verticalLineTo(8f); horizontalLineToRelative(16f); verticalLineToRelative(10f); close()
            }
        }
    }

    val Memory: ImageVector by lazy {
        vec("Memory") {
            path(fill = SolidColor(Color.White)) {
                moveTo(15f, 9f); horizontalLineTo(9f); verticalLineToRelative(6f); horizontalLineToRelative(6f); verticalLineTo(9f); close()
                moveTo(13f, 13f); horizontalLineToRelative(-2f); verticalLineToRelative(-2f); horizontalLineToRelative(2f); verticalLineToRelative(2f); close()
                moveTo(21f, 11f); verticalLineTo(9f); horizontalLineToRelative(-2f); verticalLineTo(7f)
                curveToRelative(0f, -1.1f, -0.9f, -2f, -2f, -2f); horizontalLineToRelative(-2f); verticalLineTo(3f); horizontalLineToRelative(-2f); verticalLineToRelative(2f)
                horizontalLineToRelative(-2f); verticalLineTo(3f); horizontalLineTo(9f); verticalLineToRelative(2f); horizontalLineTo(7f)
                curveTo(5.9f, 5f, 5f, 5.9f, 5f, 7f); verticalLineToRelative(2f); horizontalLineTo(3f); verticalLineToRelative(2f); horizontalLineToRelative(2f)
                verticalLineToRelative(2f); horizontalLineTo(3f); verticalLineToRelative(2f); horizontalLineToRelative(2f); verticalLineToRelative(2f)
                curveToRelative(0f, 1.1f, 0.9f, 2f, 2f, 2f); horizontalLineToRelative(2f); verticalLineToRelative(2f); horizontalLineToRelative(2f); verticalLineToRelative(-2f)
                horizontalLineToRelative(2f); verticalLineToRelative(2f); horizontalLineToRelative(2f); verticalLineToRelative(-2f); horizontalLineToRelative(2f)
                curveToRelative(1.1f, 0f, 2f, -0.9f, 2f, -2f); verticalLineToRelative(-2f); horizontalLineToRelative(2f); verticalLineToRelative(-2f); horizontalLineToRelative(-2f)
                verticalLineToRelative(-2f); horizontalLineToRelative(2f); close()
                moveTo(17f, 17f); horizontalLineTo(7f); verticalLineTo(7f); horizontalLineToRelative(10f); verticalLineToRelative(10f); close()
            }
        }
    }

    val Games: ImageVector by lazy {
        vec("Games") {
            path(fill = SolidColor(Color.White)) {
                moveTo(15f, 7.5f); verticalLineTo(2f); horizontalLineTo(9f); verticalLineToRelative(5.5f); lineToRelative(3f, 3f); lineToRelative(3f, -3f); close()
                moveTo(7.5f, 9f); horizontalLineTo(2f); verticalLineToRelative(6f); horizontalLineToRelative(5.5f); lineToRelative(3f, -3f); lineToRelative(-3f, -3f); close()
                moveTo(9f, 16.5f); verticalLineTo(22f); horizontalLineToRelative(6f); verticalLineToRelative(-5.5f); lineToRelative(-3f, -3f); lineToRelative(-3f, 3f); close()
                moveTo(16.5f, 9f); lineToRelative(-3f, 3f); lineToRelative(3f, 3f); horizontalLineTo(22f); verticalLineTo(9f); horizontalLineToRelative(-5.5f); close()
            }
        }
    }

    val Pause: ImageVector by lazy {
        vec("Pause") {
            path(fill = SolidColor(Color.White)) {
                moveTo(6f, 19f); horizontalLineToRelative(4f); verticalLineTo(5f); horizontalLineTo(6f); verticalLineToRelative(14f); close()
                moveTo(14f, 5f); verticalLineToRelative(14f); horizontalLineToRelative(4f); verticalLineTo(5f); horizontalLineToRelative(-4f); close()
            }
        }
    }

    val SkipNext: ImageVector by lazy {
        vec("SkipNext") {
            path(fill = SolidColor(Color.White)) {
                moveTo(6f, 18f); lineToRelative(8.5f, -6f); lineTo(6f, 6f); verticalLineToRelative(12f); close()
                moveTo(16f, 6f); verticalLineToRelative(12f); horizontalLineToRelative(2f); verticalLineTo(6f); horizontalLineToRelative(-2f); close()
            }
        }
    }

    val Save: ImageVector by lazy {
        vec("Save") {
            path(fill = SolidColor(Color.White)) {
                moveTo(17f, 3f); horizontalLineTo(5f); curveTo(3.89f, 3f, 3f, 3.9f, 3f, 5f); verticalLineToRelative(14f)
                curveToRelative(0f, 1.1f, 0.89f, 2f, 2f, 2f); horizontalLineToRelative(14f); curveToRelative(1.1f, 0f, 2f, -0.9f, 2f, -2f)
                verticalLineTo(7f); lineToRelative(-4f, -4f); close()
                moveTo(12f, 19f); curveToRelative(-1.66f, 0f, -3f, -1.34f, -3f, -3f); reflectiveCurveToRelative(1.34f, -3f, 3f, -3f)
                reflectiveCurveToRelative(3f, 1.34f, 3f, 3f); reflectiveCurveToRelative(-1.34f, 3f, -3f, 3f); close()
                moveTo(15f, 9f); horizontalLineTo(5f); verticalLineTo(5f); horizontalLineToRelative(10f); verticalLineToRelative(4f); close()
            }
        }
    }

    val Restore: ImageVector by lazy {
        vec("Restore") {
            path(fill = SolidColor(Color.White)) {
                moveTo(13f, 3f); curveToRelative(-4.97f, 0f, -9f, 4.03f, -9f, 9f); horizontalLineTo(1f); lineToRelative(3.89f, 3.89f)
                lineToRelative(0.07f, 0.14f); lineTo(9f, 12f); horizontalLineTo(6f)
                curveToRelative(0f, -3.87f, 3.13f, -7f, 7f, -7f); reflectiveCurveToRelative(7f, 3.13f, 7f, 7f)
                reflectiveCurveToRelative(-3.13f, 7f, -7f, 7f); curveToRelative(-1.93f, 0f, -3.68f, -0.79f, -4.94f, -2.06f)
                lineToRelative(-1.42f, 1.42f); curveTo(8.27f, 19.99f, 10.51f, 21f, 13f, 21f)
                curveToRelative(4.97f, 0f, 9f, -4.03f, 9f, -9f); reflectiveCurveToRelative(-4.03f, -9f, -9f, -9f); close()
            }
        }
    }

    val Gamepad: ImageVector by lazy {
        vec("Gamepad") {
            path(fill = SolidColor(Color.White)) {
                moveTo(21f, 6f); horizontalLineTo(3f); curveTo(1.9f, 6f, 1f, 6.9f, 1f, 8f); verticalLineToRelative(8f)
                curveToRelative(0f, 1.1f, 0.9f, 2f, 2f, 2f); horizontalLineToRelative(18f); curveToRelative(1.1f, 0f, 2f, -0.9f, 2f, -2f)
                verticalLineTo(8f); curveToRelative(0f, -1.1f, -0.9f, -2f, -2f, -2f); close()
                moveTo(11f, 13f); horizontalLineTo(8f); verticalLineToRelative(3f); horizontalLineTo(6f); verticalLineToRelative(-3f)
                horizontalLineTo(3f); verticalLineToRelative(-2f); horizontalLineToRelative(3f); verticalLineTo(8f); horizontalLineToRelative(2f)
                verticalLineToRelative(3f); horizontalLineToRelative(3f); verticalLineToRelative(2f); close()
                moveTo(15.5f, 15f); curveToRelative(-0.83f, 0f, -1.5f, -0.67f, -1.5f, -1.5f)
                reflectiveCurveToRelative(0.67f, -1.5f, 1.5f, -1.5f); reflectiveCurveToRelative(1.5f, 0.67f, 1.5f, 1.5f)
                reflectiveCurveToRelative(-0.67f, 1.5f, -1.5f, 1.5f); close()
                moveTo(19.5f, 12f); curveToRelative(-0.83f, 0f, -1.5f, -0.67f, -1.5f, -1.5f)
                reflectiveCurveToRelative(0.67f, -1.5f, 1.5f, -1.5f); reflectiveCurveToRelative(1.5f, 0.67f, 1.5f, 1.5f)
                reflectiveCurveToRelative(-0.67f, 1.5f, -1.5f, 1.5f); close()
            }
        }
    }

    val BugReport: ImageVector by lazy {
        vec("BugReport") {
            path(fill = SolidColor(Color.White)) {
                moveTo(20f, 8f); horizontalLineToRelative(-2.81f)
                curveToRelative(-0.45f, -0.78f, -1.07f, -1.45f, -1.82f, -1.96f); lineTo(17f, 4.41f); lineTo(15.59f, 3f)
                lineToRelative(-2.17f, 2.17f); curveTo(12.96f, 5.06f, 12.49f, 5f, 12f, 5f)
                reflectiveCurveToRelative(-0.96f, 0.06f, -1.41f, 0.17f); lineTo(8.41f, 3f); lineTo(7f, 4.41f)
                lineToRelative(1.62f, 1.63f); curveTo(7.88f, 6.55f, 7.26f, 7.22f, 6.81f, 8f); horizontalLineTo(4f); verticalLineToRelative(2f)
                horizontalLineToRelative(2.09f); curveToRelative(-0.05f, 0.33f, -0.09f, 0.66f, -0.09f, 1f); verticalLineToRelative(1f)
                horizontalLineTo(4f); verticalLineToRelative(2f); horizontalLineToRelative(2f); verticalLineToRelative(1f)
                curveToRelative(0f, 0.34f, 0.04f, 0.67f, 0.09f, 1f); horizontalLineTo(4f); verticalLineToRelative(2f); horizontalLineToRelative(2.81f)
                curveToRelative(1.04f, 1.79f, 2.97f, 3f, 5.19f, 3f); reflectiveCurveToRelative(4.15f, -1.21f, 5.19f, -3f)
                horizontalLineTo(20f); verticalLineToRelative(-2f); horizontalLineToRelative(-2.09f)
                curveToRelative(0.05f, -0.33f, 0.09f, -0.66f, 0.09f, -1f); verticalLineToRelative(-1f); horizontalLineToRelative(2f)
                verticalLineToRelative(-2f); horizontalLineToRelative(-2f); verticalLineToRelative(-1f)
                curveToRelative(0f, -0.34f, -0.04f, -0.67f, -0.09f, -1f); horizontalLineTo(20f); verticalLineTo(8f); close()
                moveTo(14f, 16f); horizontalLineToRelative(-4f); verticalLineToRelative(-2f); horizontalLineToRelative(4f); verticalLineToRelative(2f); close()
                moveTo(14f, 12f); horizontalLineToRelative(-4f); verticalLineToRelative(-2f); horizontalLineToRelative(4f); verticalLineToRelative(2f); close()
            }
        }
    }

    val Calculate: ImageVector by lazy {
        vec("Calculate") {
            path(fill = SolidColor(Color.White)) {
                moveTo(19f, 3f); horizontalLineTo(5f); curveTo(3.9f, 3f, 3f, 3.9f, 3f, 5f); verticalLineToRelative(14f)
                curveToRelative(0f, 1.1f, 0.9f, 2f, 2f, 2f); horizontalLineToRelative(14f); curveToRelative(1.1f, 0f, 2f, -0.9f, 2f, -2f)
                verticalLineTo(5f); curveToRelative(0f, -1.1f, -0.9f, -2f, -2f, -2f); close()
                moveTo(13.03f, 7.06f); lineTo(14.09f, 6f); lineToRelative(1.41f, 1.41f); lineTo(16.91f, 6f)
                lineToRelative(1.06f, 1.06f); lineToRelative(-1.41f, 1.41f); lineToRelative(1.41f, 1.41f)
                lineToRelative(-1.06f, 1.06f); lineToRelative(-1.41f, -1.41f); lineToRelative(-1.41f, 1.41f)
                lineToRelative(-1.06f, -1.06f); lineToRelative(1.41f, -1.41f); lineToRelative(-1.41f, -1.41f); close()
                moveTo(6.25f, 7.72f); horizontalLineToRelative(5f); verticalLineToRelative(1.5f); horizontalLineToRelative(-5f); verticalLineToRelative(-1.5f); close()
                moveTo(13f, 15.25f); horizontalLineToRelative(5f); verticalLineToRelative(1.5f); horizontalLineToRelative(-5f); verticalLineToRelative(-1.5f); close()
                moveTo(13f, 12.75f); horizontalLineToRelative(5f); verticalLineToRelative(1.5f); horizontalLineToRelative(-5f); verticalLineToRelative(-1.5f); close()
            }
        }
    }

    val Rewind: ImageVector by lazy {
        vec("Rewind") {
            path(fill = SolidColor(Color.White)) {
                moveTo(11f, 18f); verticalLineTo(6f); lineToRelative(-8.5f, 6f); lineToRelative(8.5f, 6f); close()
                moveTo(11.5f, 12f); lineToRelative(8.5f, 6f); verticalLineTo(6f); lineToRelative(-8.5f, 6f); close()
            }
        }
    }

    val Camera: ImageVector by lazy {
        vec("Camera") {
            path(fill = SolidColor(Color.White)) {
                moveTo(9f, 2f); lineTo(7.17f, 4f); horizontalLineTo(4f); curveTo(2.9f, 4f, 2f, 4.9f, 2f, 6f); verticalLineToRelative(12f)
                curveToRelative(0f, 1.1f, 0.9f, 2f, 2f, 2f); horizontalLineToRelative(16f); curveToRelative(1.1f, 0f, 2f, -0.9f, 2f, -2f)
                verticalLineTo(6f); curveToRelative(0f, -1.1f, -0.9f, -2f, -2f, -2f); horizontalLineToRelative(-3.17f); lineTo(15f, 2f); horizontalLineTo(9f); close()
                moveTo(12f, 17f); curveToRelative(-2.76f, 0f, -5f, -2.24f, -5f, -5f); reflectiveCurveToRelative(2.24f, -5f, 5f, -5f)
                reflectiveCurveToRelative(5f, 2.24f, 5f, 5f); reflectiveCurveToRelative(-2.24f, 5f, -5f, 5f); close()
            }
        }
    }

    val Copy: ImageVector by lazy {
        vec("Copy") {
            path(fill = SolidColor(Color.White)) {
                moveTo(16f, 1f); horizontalLineTo(4f); curveTo(2.9f, 1f, 2f, 1.9f, 2f, 3f); verticalLineToRelative(14f); horizontalLineToRelative(2f)
                verticalLineTo(3f); horizontalLineToRelative(12f); verticalLineTo(1f); close()
                moveTo(19f, 5f); horizontalLineTo(8f); curveTo(6.9f, 5f, 6f, 5.9f, 6f, 7f); verticalLineToRelative(14f)
                curveToRelative(0f, 1.1f, 0.9f, 2f, 2f, 2f); horizontalLineToRelative(11f); curveToRelative(1.1f, 0f, 2f, -0.9f, 2f, -2f)
                verticalLineTo(7f); curveToRelative(0f, -1.1f, -0.9f, -2f, -2f, -2f); close()
                moveTo(19f, 21f); horizontalLineTo(8f); verticalLineTo(7f); horizontalLineToRelative(11f); verticalLineToRelative(14f); close()
            }
        }
    }

    val Shield: ImageVector by lazy {
        vec("Shield") {
            path(fill = SolidColor(Color.White)) {
                moveTo(12f, 1f); lineTo(3f, 5f); verticalLineToRelative(6f)
                curveToRelative(0f, 5.55f, 3.84f, 10.74f, 9f, 12f); curveToRelative(5.16f, -1.26f, 9f, -6.45f, 9f, -12f); verticalLineTo(5f); lineToRelative(-9f, -4f); close()
                moveTo(10f, 17f); lineToRelative(-4f, -4f); lineToRelative(1.41f, -1.41f); lineTo(10f, 14.17f); lineToRelative(6.59f, -6.59f); lineTo(18f, 9f); lineToRelative(-8f, 8f); close()
            }
        }
    }

    val Terminal: ImageVector by lazy {
        vec("Terminal") {
            path(fill = SolidColor(Color.White)) {
                moveTo(20f, 4f); horizontalLineTo(4f); curveTo(2.9f, 4f, 2f, 4.9f, 2f, 6f); verticalLineToRelative(12f)
                curveToRelative(0f, 1.1f, 0.9f, 2f, 2f, 2f); horizontalLineToRelative(16f); curveToRelative(1.1f, 0f, 2f, -0.9f, 2f, -2f)
                verticalLineTo(6f); curveToRelative(0f, -1.1f, -0.9f, -2f, -2f, -2f); close()
                moveTo(20f, 18f); horizontalLineTo(4f); verticalLineTo(8f); horizontalLineToRelative(16f); verticalLineToRelative(10f); close()
                moveTo(6f, 10.5f); lineToRelative(3.5f, 3f); lineTo(6f, 16.5f); lineToRelative(1.2f, 1f); lineToRelative(4.7f, -4f); lineToRelative(-4.7f, -4f); close()
                moveTo(13f, 15.5f); horizontalLineToRelative(5f); verticalLineTo(17f); horizontalLineToRelative(-5f); close()
            }
        }
    }

    val Trash: ImageVector by lazy {
        vec("Trash") {
            path(fill = SolidColor(Color.White)) {
                moveTo(6f, 19f); curveToRelative(0f, 1.1f, 0.9f, 2f, 2f, 2f); horizontalLineToRelative(8f)
                curveToRelative(1.1f, 0f, 2f, -0.9f, 2f, -2f); verticalLineTo(7f); horizontalLineTo(6f); verticalLineToRelative(12f); close()
                moveTo(19f, 4f); horizontalLineToRelative(-3.5f); lineToRelative(-1f, -1f); horizontalLineToRelative(-5f)
                lineToRelative(-1f, 1f); horizontalLineTo(5f); verticalLineToRelative(2f); horizontalLineToRelative(14f); verticalLineTo(4f); close()
            }
        }
    }

    val MoreVert: ImageVector by lazy {
        vec("MoreVert") {
            path(fill = SolidColor(Color.White)) {
                moveTo(12f, 8f); curveToRelative(1.1f, 0f, 2f, -0.9f, 2f, -2f); reflectiveCurveToRelative(-0.9f, -2f, -2f, -2f)
                reflectiveCurveToRelative(-2f, 0.9f, -2f, 2f); reflectiveCurveToRelative(0.9f, 2f, 2f, 2f); close()
                moveTo(12f, 10f); curveToRelative(-1.1f, 0f, -2f, 0.9f, -2f, 2f); reflectiveCurveToRelative(0.9f, 2f, 2f, 2f)
                reflectiveCurveToRelative(2f, -0.9f, 2f, -2f); reflectiveCurveToRelative(-0.9f, -2f, -2f, -2f); close()
                moveTo(12f, 16f); curveToRelative(-1.1f, 0f, -2f, 0.9f, -2f, 2f); reflectiveCurveToRelative(0.9f, 2f, 2f, 2f)
                reflectiveCurveToRelative(2f, -0.9f, 2f, -2f); reflectiveCurveToRelative(-0.9f, -2f, -2f, -2f); close()
            }
        }
    }

    val Close: ImageVector by lazy {
        vec("Close") {
            path(fill = SolidColor(Color.White)) {
                moveTo(19f, 6.41f); lineTo(17.59f, 5f); lineTo(12f, 10.59f); lineTo(6.41f, 5f); lineTo(5f, 6.41f)
                lineTo(10.59f, 12f); lineTo(5f, 17.59f); lineTo(6.41f, 19f); lineTo(12f, 13.41f); lineTo(17.59f, 19f)
                lineTo(19f, 17.59f); lineTo(13.41f, 12f); close()
            }
        }
    }

    val Sliders: ImageVector by lazy {
        vec("Sliders") {
            path(fill = SolidColor(Color.White)) {
                moveTo(3f, 17f); verticalLineToRelative(2f); horizontalLineToRelative(6f); verticalLineToRelative(-2f); horizontalLineTo(3f); close()
                moveTo(3f, 5f); verticalLineToRelative(2f); horizontalLineToRelative(10f); verticalLineTo(5f); horizontalLineTo(3f); close()
                moveTo(13f, 21f); verticalLineToRelative(-2f); horizontalLineToRelative(8f); verticalLineToRelative(-2f); horizontalLineToRelative(-8f); verticalLineToRelative(-2f); horizontalLineToRelative(-2f); verticalLineToRelative(6f); horizontalLineToRelative(2f); close()
                moveTo(7f, 9f); verticalLineToRelative(2f); horizontalLineTo(3f); verticalLineToRelative(2f); horizontalLineToRelative(4f); verticalLineToRelative(2f); horizontalLineToRelative(2f); verticalLineTo(9f); horizontalLineTo(7f); close()
                moveTo(21f, 13f); verticalLineToRelative(-2f); horizontalLineTo(11f); verticalLineToRelative(2f); horizontalLineToRelative(10f); close()
                moveTo(15f, 9f); horizontalLineToRelative(2f); verticalLineTo(7f); horizontalLineToRelative(4f); verticalLineTo(5f); horizontalLineToRelative(-4f); verticalLineTo(3f); horizontalLineToRelative(-2f); verticalLineToRelative(6f); close()
            }
        }
    }
}

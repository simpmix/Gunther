package com.gunther.ps4emu

import android.os.Bundle
import android.view.InputDevice
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.WindowManager
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import com.gunther.ps4emu.native.EmulatorBridge
import com.gunther.ps4emu.native.PadButton
import com.gunther.ps4emu.platform.ControllerManager
import com.gunther.ps4emu.platform.ThermalGovernor
import com.gunther.ps4emu.ui.theme.GuntherTheme

class MainActivity : ComponentActivity() {

    private var thermalGovernor: ThermalGovernor? = null
    private var controllerManager: ControllerManager? = null
    private var motionActive: Boolean = true

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        thermalGovernor = ThermalGovernor(this)
        controllerManager = ControllerManager(this) { ax, ay, az, gx, gy, gz ->
            if (motionActive) {
                EmulatorBridge.nativeSetMotion(ax, ay, az, gx, gy, gz)
            }
        }
        setContent {
            GuntherTheme {
                GuntherApp(
                    thermalGovernor = thermalGovernor,
                    controllerManager = controllerManager,
                    onMotionToggle = { enabled ->
                        motionActive = enabled
                        if (enabled) controllerManager?.startSensors()
                        else controllerManager?.stopSensors()
                    }
                )
            }
        }
    }

    override fun onResume() {
        super.onResume()
        if (motionActive) controllerManager?.startSensors()
    }

    override fun onPause() {
        controllerManager?.stopSensors()
        super.onPause()
    }

    override fun onDestroy() {
        controllerManager?.stopSensors()
        thermalGovernor?.close()
        super.onDestroy()
    }

    override fun onKeyDown(keyCode: Int, event: KeyEvent): Boolean {
        val mask = mapKeyToPadButton(keyCode)
        if (mask != 0) {
            EmulatorBridge.nativeSetButton(mask, true)
            return true
        }
        return super.onKeyDown(keyCode, event)
    }

    override fun onKeyUp(keyCode: Int, event: KeyEvent): Boolean {
        val mask = mapKeyToPadButton(keyCode)
        if (mask != 0) {
            EmulatorBridge.nativeSetButton(mask, false)
            return true
        }
        return super.onKeyUp(keyCode, event)
    }

    override fun onGenericMotionEvent(event: MotionEvent): Boolean {
        if ((event.source and InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK &&
            event.action == MotionEvent.ACTION_MOVE
        ) {
            val lx = ((event.getAxisValue(MotionEvent.AXIS_X).coerceIn(-1f, 1f) + 1f) * 127.5f).toInt()
            val ly = ((event.getAxisValue(MotionEvent.AXIS_Y).coerceIn(-1f, 1f) + 1f) * 127.5f).toInt()
            val rx = ((event.getAxisValue(MotionEvent.AXIS_Z).coerceIn(-1f, 1f) + 1f) * 127.5f).toInt()
            val ry = ((event.getAxisValue(MotionEvent.AXIS_RZ).coerceIn(-1f, 1f) + 1f) * 127.5f).toInt()
            EmulatorBridge.nativeSetSticks(lx, ly, rx, ry)

            val l2 = (event.getAxisValue(MotionEvent.AXIS_LTRIGGER).coerceIn(0f, 1f) * 255f).toInt()
            val r2 = (event.getAxisValue(MotionEvent.AXIS_RTRIGGER).coerceIn(0f, 1f) * 255f).toInt()
            EmulatorBridge.nativeSetTriggers(l2, r2)

            val hatX = event.getAxisValue(MotionEvent.AXIS_HAT_X)
            val hatY = event.getAxisValue(MotionEvent.AXIS_HAT_Y)
            EmulatorBridge.nativeSetButton(PadButton.LEFT, hatX < -0.5f)
            EmulatorBridge.nativeSetButton(PadButton.RIGHT, hatX > 0.5f)
            EmulatorBridge.nativeSetButton(PadButton.UP, hatY < -0.5f)
            EmulatorBridge.nativeSetButton(PadButton.DOWN, hatY > 0.5f)
            return true
        }
        return super.onGenericMotionEvent(event)
    }

    private fun mapKeyToPadButton(keyCode: Int): Int = when (keyCode) {
        KeyEvent.KEYCODE_BUTTON_A -> PadButton.CROSS
        KeyEvent.KEYCODE_BUTTON_B -> PadButton.CIRCLE
        KeyEvent.KEYCODE_BUTTON_X -> PadButton.SQUARE
        KeyEvent.KEYCODE_BUTTON_Y -> PadButton.TRIANGLE
        KeyEvent.KEYCODE_BUTTON_L1 -> PadButton.L1
        KeyEvent.KEYCODE_BUTTON_R1 -> PadButton.R1
        KeyEvent.KEYCODE_BUTTON_L2 -> PadButton.L2
        KeyEvent.KEYCODE_BUTTON_R2 -> PadButton.R2
        KeyEvent.KEYCODE_BUTTON_THUMBL -> PadButton.L3
        KeyEvent.KEYCODE_BUTTON_THUMBR -> PadButton.R3
        KeyEvent.KEYCODE_BUTTON_START -> PadButton.OPTIONS
        KeyEvent.KEYCODE_BUTTON_SELECT -> PadButton.TOUCHPAD
        KeyEvent.KEYCODE_DPAD_UP -> PadButton.UP
        KeyEvent.KEYCODE_DPAD_DOWN -> PadButton.DOWN
        KeyEvent.KEYCODE_DPAD_LEFT -> PadButton.LEFT
        KeyEvent.KEYCODE_DPAD_RIGHT -> PadButton.RIGHT
        else -> 0
    }
}

package com.gunther.ps4emu.platform

import android.content.Context
import android.hardware.Sensor
import android.hardware.SensorEvent
import android.hardware.SensorEventListener
import android.hardware.SensorManager
import android.os.Build
import android.os.VibrationEffect
import android.os.Vibrator
import android.os.VibratorManager

/**
 * Hardware DualShock 4 peripheral adapter:
 *  - Streams 6-axis gyro/accelerometer samples for scePadReadState motion control
 *  - Drives Android Vibrator / dual-motor haptics from guest scePadSetVibration
 */
class ControllerManager(
    context: Context,
    private val onMotionSample: (ax: Float, ay: Float, az: Float, gx: Float, gy: Float, gz: Float) -> Unit
) : SensorEventListener {

    private val sensorManager = context.getSystemService(Context.SENSOR_SERVICE) as? SensorManager
    private val accelSensor = sensorManager?.getDefaultSensor(Sensor.TYPE_ACCELEROMETER)
    private val gyroSensor = sensorManager?.getDefaultSensor(Sensor.TYPE_GYROSCOPE)
    private val vibrator: Vibrator? = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
        (context.getSystemService(Context.VIBRATOR_MANAGER_SERVICE) as? VibratorManager)?.defaultVibrator
    } else {
        @Suppress("DEPRECATION")
        context.getSystemService(Context.VIBRATOR_SERVICE) as? Vibrator
    }

    private var ax = 0f; private var ay = 0f; private var az = 9.81f
    private var gx = 0f; private var gy = 0f; private var gz = 0f

    fun startSensors() {
        accelSensor?.let { sensorManager?.registerListener(this, it, SensorManager.SENSOR_DELAY_GAME) }
        gyroSensor?.let { sensorManager?.registerListener(this, it, SensorManager.SENSOR_DELAY_GAME) }
    }

    fun stopSensors() {
        sensorManager?.unregisterListener(this)
    }

    fun applyRumble(largeMotor: Int, smallMotor: Int, durationMs: Long = 90L) {
        val vib = vibrator ?: return
        val strength = ((largeMotor * 0.7f + smallMotor * 0.3f).toInt()).coerceIn(0, 255)
        if (strength < 8 || !vib.hasVibrator()) return
        runCatching {
            vib.vibrate(VibrationEffect.createOneShot(durationMs, strength))
        }
    }

    override fun onSensorChanged(event: SensorEvent) {
        when (event.sensor.type) {
            Sensor.TYPE_ACCELEROMETER -> {
                ax = event.values[0]; ay = event.values[1]; az = event.values[2]
            }
            Sensor.TYPE_GYROSCOPE -> {
                gx = event.values[0]; gy = event.values[1]; gz = event.values[2]
            }
        }
        onMotionSample(ax, ay, az, gx, gy, gz)
    }

    override fun onAccuracyChanged(sensor: Sensor?, accuracy: Int) = Unit
}

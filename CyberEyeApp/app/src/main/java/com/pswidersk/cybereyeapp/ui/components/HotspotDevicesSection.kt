package com.pswidersk.cybereyeapp.ui.components

import androidx.compose.animation.AnimatedVisibility
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Add
import androidx.compose.material.icons.filled.CheckCircle
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateListOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.pswidersk.cybereyeapp.AppState
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.async
import kotlinx.coroutines.awaitAll
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Semaphore
import kotlinx.coroutines.sync.withPermit
import kotlinx.coroutines.withContext
import java.net.InterfaceAddress
import java.net.NetworkInterface
import java.util.Collections

data class ConnectedDevice(
    val ip: String,
)

object HotspotScanner {

    private fun findHotspotInterfaceAddress(): InterfaceAddress? {
        val interfaces = Collections.list(NetworkInterface.getNetworkInterfaces())
        for (intf in interfaces) {
            val name = intf.name.lowercase()
            if ("ap" in name || "wlan" in name || "swlan" in name) {
                for (addr in intf.interfaceAddresses) {
                    val inet = addr.address
                    if (!inet.isLoopbackAddress && inet.address.size == 4) {
                        return addr
                    }
                }
            }
        }
        return null
    }

    private fun baseSubnet(addr: InterfaceAddress): String {
        val bytes = addr.address.address
        return "${bytes[0].toInt() and 0xFF}.${bytes[1].toInt() and 0xFF}.${bytes[2].toInt() and 0xFF}"
    }

    private fun pingHost(ip: String, timeoutSeconds: Int = 1): Boolean {
        return try {
            val process =
                ProcessBuilder("/system/bin/ping", "-c", "1", "-W", timeoutSeconds.toString(), ip)
                    .redirectErrorStream(true)
                    .start()
            process.waitFor() == 0
        } catch (_: Exception) {
            false
        }
    }

    suspend fun scanConnectedDevices(): List<ConnectedDevice> = withContext(Dispatchers.IO) {
        val hotspotAddr = findHotspotInterfaceAddress() ?: return@withContext emptyList()
        val base = baseSubnet(hotspotAddr)
        val myIp = hotspotAddr.address.hostAddress

        val semaphore = Semaphore(32)

        val results = (1..254).map { i ->
            async {
                val ip = "$base.$i"
                if (ip == myIp) return@async null
                semaphore.withPermit {
                    if (pingHost(ip)) ConnectedDevice(ip = ip) else null
                }
            }
        }.awaitAll()

        results.filterNotNull().sortedBy {
            it.ip.split(".").last().toIntOrNull() ?: 0
        }
    }
}

@Composable
fun HotspotDevicesSection() {
    val coroutineScope = rememberCoroutineScope()

    val devices = remember { mutableStateListOf<ConnectedDevice>() }
    var isScanning by remember { mutableStateOf(false) }

    fun rescan() {
        if (isScanning) return
        coroutineScope.launch {
            isScanning = true
            val result = HotspotScanner.scanConnectedDevices()
            devices.clear()
            devices.addAll(result)
            isScanning = false
        }
    }

    LaunchedEffect(Unit) { rescan() }

    Column {
        SectionTitle("Hotspot Devices")

        if (isScanning) {
            CircularProgressIndicator(modifier = Modifier.size(20.dp), strokeWidth = 2.dp)
        } else {
            IconButton(onClick = { rescan() }) {
                Icon(
                    Icons.Default.Refresh,
                    contentDescription = "Rescan",
                    tint = Color.White,
                    modifier = Modifier.size(47.dp)
                )
            }
        }

        Spacer(Modifier.height(8.dp))

        AnimatedVisibility(visible = !isScanning && devices.isEmpty()) {
            Text(
                "No connected devices found",
                fontSize = 14.sp,
            )
        }

        LazyColumn(
            modifier = Modifier
                .fillMaxWidth()
                .height(100.dp),
            verticalArrangement = Arrangement.spacedBy(4.dp)
        ) {
            items(devices, key = { it.ip }) { device ->
                DeviceRow(device)
                HorizontalDivider(color = Color.White.copy(alpha = 0.1f))
            }
        }
    }
}

@Composable
private fun DeviceRow(device: ConnectedDevice) {
    val isSelected = AppState.cameraIp.value == device.ip

    Row(
        modifier = Modifier.fillMaxWidth(),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.SpaceBetween
    ) {
        Text(
            text = device.ip,
            fontSize = 14.sp,
        )

        IconButton(
            onClick = { AppState.cameraIp.value = device.ip },
            modifier = Modifier.size(47.dp)
        ) {
            Icon(
                imageVector = if (isSelected) Icons.Default.CheckCircle else Icons.Default.Add,
                contentDescription = if (isSelected) "Selected as camera IP" else "Use as camera IP",
                tint = if (isSelected) Color.Green else Color.White,
                modifier = Modifier.size(32.dp)
            )
        }
    }
}
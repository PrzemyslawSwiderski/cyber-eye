package com.pswidersk.cybereyeapp.ui.components

import androidx.compose.animation.AnimatedVisibility
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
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
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateListOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.pswidersk.cybereyeapp.AppState
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.async
import kotlinx.coroutines.awaitAll
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.channelFlow
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Semaphore
import kotlinx.coroutines.sync.withPermit
import kotlinx.coroutines.withContext
import java.net.InterfaceAddress
import java.net.NetworkInterface
import java.util.Collections

data class ConnectedDevice(
    val interfaceName: String,
    val ip: String,
)

object NetworkScanner {

    private fun findAllValidInterfaces(): List<Pair<String, InterfaceAddress>> {
        val matched = mutableListOf<Pair<String, InterfaceAddress>>()
        try {
            val interfaces = Collections.list(NetworkInterface.getNetworkInterfaces())
            for (intf in interfaces) {
                if (!intf.isUp || intf.isLoopback) continue
                for (addr in intf.interfaceAddresses) {
                    val inet = addr.address
                    if (!inet.isLoopbackAddress && inet.address.size == 4) {
                        matched.add(Pair(intf.displayName, addr))
                    }
                }
            }
        } catch (_: Exception) {
        }
        return matched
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

    fun scanConnectedDevicesFlow(): Flow<ConnectedDevice> = channelFlow {
        val interfaces = withContext(Dispatchers.IO) { findAllValidInterfaces() }
        if (interfaces.isEmpty()) return@channelFlow

        val semaphore = Semaphore(48)

        withContext(Dispatchers.IO) {
            interfaces.flatMap { (interfaceName, addr) ->
                val base = baseSubnet(addr)
                val myIp = addr.address.hostAddress

                (1..254).map { i ->
                    async {
                        val ip = "$base.$i"
                        if (ip != myIp) {
                            semaphore.withPermit {
                                if (pingHost(ip)) {
                                    send(ConnectedDevice(interfaceName = interfaceName, ip = ip))
                                }
                            }
                        }
                    }
                }
            }.awaitAll()
        }
    }
}

@Composable
fun NetworkDevicesSection() {
    val coroutineScope = rememberCoroutineScope()
    val discoveredDevices = remember { mutableStateListOf<ConnectedDevice>() }
    var isScanning by remember { mutableStateOf(false) }

    fun rescan() {
        if (isScanning) return
        coroutineScope.launch {
            isScanning = true
            discoveredDevices.clear()

            NetworkScanner.scanConnectedDevicesFlow().collect { device ->
                val insertIndex = discoveredDevices.indexOfFirst {
                    val currentLastByte = it.ip.split(".").last().toIntOrNull() ?: 0
                    val newLastByte = device.ip.split(".").last().toIntOrNull() ?: 0
                    newLastByte < currentLastByte
                }
                if (insertIndex == -1) {
                    discoveredDevices.add(device)
                } else {
                    discoveredDevices.add(insertIndex, device)
                }
            }
            isScanning = false
        }
    }

    Column {
        SectionTitle("Network Devices")

        Row(
            modifier = Modifier.fillMaxWidth(),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.Center,
        ) {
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
        }

        Spacer(Modifier.height(8.dp))

        AnimatedVisibility(visible = !isScanning && discoveredDevices.isEmpty()) {
            Text(
                "No connected devices found",
                fontSize = 14.sp,
                modifier = Modifier.padding(vertical = 8.dp)
            )
        }

        if (discoveredDevices.isNotEmpty()) {
            LazyColumn(
                modifier = Modifier
                    .fillMaxWidth()
                    .height(180.dp),
                verticalArrangement = Arrangement.spacedBy(4.dp)
            ) {
                items(discoveredDevices, key = { "${it.interfaceName}-${it.ip}" }) { device ->
                    DeviceRow(device)
                    HorizontalDivider(color = Color.White.copy(alpha = 0.1f))
                }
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
        Row(
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(12.dp)
        ) {
            Text(
                text = "[${device.interfaceName}]",
                fontSize = 12.sp,
                fontWeight = FontWeight.Bold,
                color = Color.Gray
            )
            Text(
                text = device.ip,
                fontSize = 14.sp,
                color = Color.White
            )
        }

        IconButton(
            onClick = { AppState.cameraIp.value = device.ip },
            modifier = Modifier.size(40.dp)
        ) {
            Icon(
                imageVector = if (isSelected) Icons.Default.CheckCircle else Icons.Default.Add,
                contentDescription = if (isSelected) "Selected" else "Use IP",
                tint = if (isSelected) Color.Green else Color.White,
                modifier = Modifier.size(24.dp)
            )
        }
    }
}

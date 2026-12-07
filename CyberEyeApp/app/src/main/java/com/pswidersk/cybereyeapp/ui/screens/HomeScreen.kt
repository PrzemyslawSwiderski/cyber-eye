package com.pswidersk.cybereyeapp.ui.screens

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import com.pswidersk.cybereyeapp.ui.components.CameraHeaderSection
import com.pswidersk.cybereyeapp.ui.components.CameraRebootSection
import com.pswidersk.cybereyeapp.ui.components.FilesSection
import com.pswidersk.cybereyeapp.ui.components.NetworkDevicesSection
import com.pswidersk.cybereyeapp.ui.components.IpConnectionSection
import com.pswidersk.cybereyeapp.ui.components.MusicControlSection
import com.pswidersk.cybereyeapp.ui.components.SectionDivider
import com.pswidersk.cybereyeapp.ui.components.VideoControlSection
import com.pswidersk.cybereyeapp.ui.components.WifiSection

@Composable
fun HomeScreen(
    modifier: Modifier = Modifier,
    onShowVideoClick: () -> Unit
) {
    val scrollState = rememberScrollState()

    Column(
        modifier = modifier
            .fillMaxSize()
            .verticalScroll(scrollState),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.Center
    ) {
        Card(
            modifier = Modifier
                .padding(16.dp)
                .width(350.dp),
            elevation = CardDefaults.cardElevation(4.dp)
        ) {
            Column(
                modifier = Modifier
                    .padding(24.dp)
                    .fillMaxWidth(),
                horizontalAlignment = Alignment.CenterHorizontally
            ) {
                CameraHeaderSection(onShowVideoClick)
                SectionDivider()

                IpConnectionSection()
                SectionDivider()

                WifiSection()
                SectionDivider()

                NetworkDevicesSection()
                SectionDivider()

                VideoControlSection()
                SectionDivider()

                MusicControlSection()
                SectionDivider()

                FilesSection()
                SectionDivider()

                CameraRebootSection()
            }
        }
    }
}
package com.ak4ne.arthooktest;

import android.content.Context;
import android.content.pm.ApplicationInfo;
import android.content.res.AssetFileDescriptor;
import android.os.Build;
import android.os.Process;

import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;

import com.ak4ne.arthooktest.testkit.TestEnvironment;

import org.junit.Test;
import org.junit.runner.RunWith;

import java.io.IOException;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.Enumeration;
import java.util.HashSet;
import java.util.List;
import java.util.Set;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

import dalvik.system.BaseDexClassLoader;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertTrue;

/** Check the installed test APK without running JNI_OnLoad. */
@RunWith(AndroidJUnit4.class)
public class NativePackagingTest {
    private final Context app = InstrumentationRegistry.getInstrumentation().getTargetContext();
    private final String fixtureAbi = app.getString(R.string.art_fixture_abi);
    private final boolean fixtureOnly = !"universal".equals(fixtureAbi);

    @Test
    public void applicationLoaderFindsTheNativeLibrary() {
        BaseDexClassLoader loader = (BaseDexClassLoader) app.getClassLoader();
        assertNotNull("Missing artbaseline for " + TestEnvironment.describe(), loader.findLibrary("artbaseline"));
        if (!fixtureOnly) {
            assertNotNull("Missing arthooktest for " + TestEnvironment.describe(), loader.findLibrary("arthooktest"));
        }
    }

    @Test
    public void nativeEntriesArePageAligned() throws IOException {
        ApplicationInfo info = app.getApplicationInfo();
        List<String> paths = new ArrayList<>();
        paths.add(info.sourceDir);
        if (info.splitSourceDirs != null) paths.addAll(Arrays.asList(info.splitSourceDirs));
        List<String> supported = Arrays.asList(Process.is64Bit()
                ? Build.SUPPORTED_64_BIT_ABIS : Build.SUPPORTED_32_BIT_ABIS);
        Set<String> baselineAbis = new HashSet<>();
        Set<String> bridgeAbis = new HashSet<>();
        for (String path : paths) {
            try (ZipFile apk = new ZipFile(path)) {
                Enumeration<? extends ZipEntry> entries = apk.entries();
                while (entries.hasMoreElements()) {
                    ZipEntry entry = entries.nextElement();
                    String name = entry.getName();
                    if (!name.startsWith("lib/")) continue;
                    String[] parts = name.split("/");
                    if (parts.length != 3) continue;
                    String abi = parts[1];
                    if ("libartbaseline.so".equals(parts[2])) {
                        assertTrue("Duplicate " + name, baselineAbis.add(abi));
                    } else if ("libarthooktest.so".equals(parts[2])) {
                        assertTrue("Duplicate " + name, bridgeAbis.add(abi));
                    } else {
                        continue;
                    }
                    // Check the 64-bit APK entries even when this phone has 4 KiB pages.
                    long alignment = abi.equals("arm64-v8a") || abi.equals("x86_64") ? 16384 : 4096;
                    assertEquals(name + " is compressed", ZipEntry.STORED, entry.getMethod());
                    try (AssetFileDescriptor fd = app.getAssets().openNonAssetFd(name)) {
                        assertEquals(name + " offset " + fd.getStartOffset() + " needs " + alignment
                                + " byte alignment", 0, fd.getStartOffset() % alignment);
                    }
                }
            }
        }
        assertFalse("No JNI fixture for " + supported, Collections.disjoint(baselineAbis, supported));
        if (fixtureOnly) {
            assertEquals("Unexpected JNI fixture ABIs", Collections.singleton(fixtureAbi), baselineAbis);
            assertTrue("Unexpected bridge in fixture APK " + bridgeAbis, bridgeAbis.isEmpty());
        } else {
            assertEquals("Native library ABI sets differ", baselineAbis, bridgeAbis);
        }
    }
}

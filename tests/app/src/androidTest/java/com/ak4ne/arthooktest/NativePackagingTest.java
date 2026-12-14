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
import java.util.Enumeration;
import java.util.List;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

import dalvik.system.BaseDexClassLoader;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertTrue;

/** Check the installed test APK without running JNI_OnLoad. */
@RunWith(AndroidJUnit4.class)
public class NativePackagingTest {
    private final Context app = InstrumentationRegistry.getInstrumentation().getTargetContext();

    @Test
    public void applicationLoaderFindsTheNativeLibrary() {
        BaseDexClassLoader loader = (BaseDexClassLoader) app.getClassLoader();
        assertNotNull("Missing native library for " + TestEnvironment.describe(),
                loader.findLibrary("arthooktest"));
    }

    @Test
    public void nativeEntriesArePageAligned() throws IOException {
        ApplicationInfo info = app.getApplicationInfo();
        List<String> paths = new ArrayList<>();
        paths.add(info.sourceDir);
        if (info.splitSourceDirs != null) paths.addAll(Arrays.asList(info.splitSourceDirs));
        List<String> supported = Arrays.asList(Process.is64Bit()
                ? Build.SUPPORTED_64_BIT_ABIS : Build.SUPPORTED_32_BIT_ABIS);
        boolean compatible = false;
        for (String path : paths) {
            try (ZipFile apk = new ZipFile(path)) {
                Enumeration<? extends ZipEntry> entries = apk.entries();
                while (entries.hasMoreElements()) {
                    ZipEntry entry = entries.nextElement();
                    String name = entry.getName();
                    if (!name.startsWith("lib/") || !name.endsWith("/libarthooktest.so")) continue;
                    String abi = name.split("/")[1];
                    compatible |= supported.contains(abi);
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
        assertTrue("No native test library for " + supported, compatible);
    }
}

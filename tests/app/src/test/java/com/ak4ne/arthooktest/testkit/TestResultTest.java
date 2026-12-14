package com.ak4ne.arthooktest.testkit;

import org.junit.Test;

import java.util.Locale;

import static org.junit.Assert.assertEquals;

public class TestResultTest {
    @Test
    public void copiedDurationsUseAsciiDigitsAcrossLocales() {
        Locale previous = Locale.getDefault(Locale.Category.FORMAT);
        try {
            Locale.setDefault(Locale.Category.FORMAT, Locale.forLanguageTag("ar-EG-u-nu-arab"));
            TestResult result = new TestResult("Sample", "sum", TestResult.Status.FAIL,
                    "unexpected value", 1234);
            assertEquals("[FAIL] Sample/sum (1234ms), unexpected value", result.toString());
        } finally {
            Locale.setDefault(Locale.Category.FORMAT, previous);
        }
    }
}

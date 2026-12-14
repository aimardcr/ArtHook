package com.ak4ne.arthooktest.testkit;

import org.junit.Test;

import static org.junit.Assert.assertThrows;
import static org.junit.Assert.assertTrue;

public class FloatingPointAssertTest {
    @Test
    public void unexpectedNaNIsAFailure() {
        assertThrows(AssertionError.class, () -> Assert.expectEq(2.5, Double.NaN, 1e-6));
    }

    @Test
    public void unexpectedNaNIncludesTheFailureContext() {
        AssertionError error = assertThrows(AssertionError.class,
                () -> Assert.expectEq(2.5, Double.NaN, 1e-6, "float argument"));
        assertTrue(error.getMessage().contains("float argument"));
    }

    @Test
    public void specialValuesMustMatch() {
        Assert.expectEq(Double.NaN, Double.NaN, 0.0);
        Assert.expectEq(Double.POSITIVE_INFINITY, Double.POSITIVE_INFINITY, 0.0);
        assertThrows(AssertionError.class, () -> Assert.expectEq(Double.NaN, 1.0, 0.0));
        assertThrows(AssertionError.class, () ->
                Assert.expectEq(Double.POSITIVE_INFINITY, Double.NEGATIVE_INFINITY, 0.0));
    }

    @Test
    public void acceptsTheToleranceBoundaryAndSignedZero() {
        Assert.expectEq(1.0, 1.25, 0.25);
        Assert.expectEq(0.0, -0.0, 0.0);
        assertThrows(AssertionError.class, () -> Assert.expectEq(1.0, 1.25, 0.125));
    }
}

package com.ak4ne.arthooktest.testkit;

public final class TestResult {
    public enum Status { PASS, FAIL, SKIP, TIMEOUT }

    public final String category;
    public final String name;
    public final Status status;
    public final String reason;
    public final long durationMs;

    public TestResult(String category, String name, Status status, String reason, long durationMs) {
        this.category   = category;
        this.name       = name;
        this.status     = status;
        this.reason     = reason;
        this.durationMs = durationMs;
    }

    @Override public String toString() {
        // Copied logs should use the same decimal digits on every device.
        return "[" + status + "] " + category + "/" + name + " (" + durationMs + "ms)"
                + (reason == null ? "" : ", " + reason);
    }
}

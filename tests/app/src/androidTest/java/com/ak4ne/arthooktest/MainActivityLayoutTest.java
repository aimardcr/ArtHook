package com.ak4ne.arthooktest;

import android.view.View;
import android.widget.ScrollView;
import android.widget.TextView;

import androidx.test.core.app.ActivityScenario;
import androidx.test.ext.junit.runners.AndroidJUnit4;

import org.junit.Test;
import org.junit.runner.RunWith;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertTrue;

@RunWith(AndroidJUnit4.class)
public class MainActivityLayoutTest {
    private static void layout(MainActivity activity, int widthDp, int heightDp) {
        View root = activity.findViewById(R.id.root);
        float density = activity.getResources().getDisplayMetrics().density;
        int width = Math.round(widthDp * density);
        int height = Math.round(heightDp * density);
        root.measure(View.MeasureSpec.makeMeasureSpec(width, View.MeasureSpec.EXACTLY),
                View.MeasureSpec.makeMeasureSpec(height, View.MeasureSpec.EXACTLY));
        root.layout(0, 0, width, height);
    }

    @Test
    public void shortWindowLeavesRoomForResults() {
        try (ActivityScenario<MainActivity> scenario = ActivityScenario.launch(MainActivity.class)) {
            scenario.onActivity(activity -> {
                layout(activity, 480, 240);
                ScrollView controls = activity.findViewById(R.id.controls_scroll);
                View results = activity.findViewById(R.id.log_scroll);
                TextView log = activity.findViewById(R.id.log);
                View root = activity.findViewById(R.id.root);
                int required = 2 * log.getLineHeight() + log.getCompoundPaddingTop()
                        + log.getCompoundPaddingBottom() + results.getPaddingTop()
                        + results.getPaddingBottom();
                assertTrue("results=" + results.getHeight() + " required=" + required
                                + " root=" + root.getHeight() + " top=" + root.getPaddingTop()
                                + " bottom=" + root.getPaddingBottom() + " controls=" + controls.getHeight(),
                        results.getHeight() >= required);
                assertTrue("controls hidden", controls.getHeight() > 0);
                assertTrue("unreachable categories", controls.canScrollVertically(1));
                assertEquals(controls.getBottom(), results.getTop());
            });
        }
    }

    @Test
    public void tallWindowGivesUnusedControlSpaceToResults() {
        try (ActivityScenario<MainActivity> scenario = ActivityScenario.launch(MainActivity.class)) {
            scenario.onActivity(activity -> {
                layout(activity, 400, 960);
                ScrollView controls = activity.findViewById(R.id.controls_scroll);
                View results = activity.findViewById(R.id.log_scroll);
                View root = activity.findViewById(R.id.root);
                assertTrue(controls.getHeight() <= controls.getChildAt(0).getMeasuredHeight());
                assertEquals(controls.getBottom(), results.getTop());
                assertEquals(root.getHeight() - root.getPaddingBottom(), results.getBottom());
            });
        }
    }
}

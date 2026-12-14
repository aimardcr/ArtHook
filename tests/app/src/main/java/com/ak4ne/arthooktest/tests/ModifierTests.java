package com.ak4ne.arthooktest.tests;

import com.ak4ne.arthooktest.Targets;
import com.ak4ne.arthooktest.testkit.Assert;
import com.ak4ne.arthooktest.testkit.NativeBridge;
import com.ak4ne.arthooktest.testkit.TestRunner;

public final class ModifierTests {
    public static final String CAT = "Modifiers";

    public static void register(TestRunner r) {
        r.add(CAT, "synchronized_method", () -> {
            Targets t = new Targets();
            int before = t.syncIncrement();
            NativeBridge.installOrSkip("synchronized_method");
            try {
                int hooked = t.syncIncrement();
                Assert.expectEq(Targets.SENTINEL_INT, hooked, "hook return");
                Assert.expectEq(1L, NativeBridge.lastLongArg("synchronized_method", 0),
                                "replacement must hold the receiver monitor");
            } finally {
                NativeBridge.uninstallHook("synchronized_method");
            }
            int restored = t.syncIncrement();
            Assert.expectEq(before + 1, restored, "monitor still works post-unhook");
        });

        r.add(CAT, "final_method", () -> {
            Targets t = new Targets();
            Assert.expectEq(42, t.finalReturn42(), "pre");
            NativeBridge.installOrSkip("final_method");
            try {
                Assert.expectEq(Targets.SENTINEL_INT, t.finalReturn42());
            } finally {
                NativeBridge.uninstallHook("final_method");
            }
            Assert.expectEq(42, t.finalReturn42(), "post");
        });

        r.add(CAT, "abstract_method_graceful", () -> {
            // We try to hook an abstract method. Either the engine refuses
            // (any non-zero status is acceptable) OR it installs but the
            // hook never fires (abstract methods aren't directly invoked).
            // Either way, we should not crash.
            int rc = NativeBridge.installHook("abstract_method");
            if (rc != 0) {
                // graceful refusal, what we hope for
                return;
            }
            try {
                Targets.ConcreteAbstract c = new Targets.ConcreteAbstract();
                int v = c.abstractM();
                // Concrete override should still return 7, hooking the
                // *abstract* slot shouldn't affect the concrete's vtable
                // entry.
                Assert.expectEq(7, v, "concrete override should be intact");
            } finally {
                NativeBridge.uninstallHook("abstract_method");
            }
        });

        r.add(CAT, "native_registered_via_register_natives", () -> {
            Assert.expectEq(5, Targets.nativeAddJni(2, 3), "pre");
            NativeBridge.installOrSkip("native_registered");
            try {
                Assert.expectEq(Targets.SENTINEL_INT, Targets.nativeAddJni(2, 3));
            } finally {
                NativeBridge.uninstallHook("native_registered");
            }
            Assert.expectEq(5, Targets.nativeAddJni(2, 3), "post");
        });

        r.add(CAT, "native_lazy_before_first_call", () -> {
            Assert.expectEq(NativeBridge.STATUS_UNSUPPORTED_TARGET,
                    NativeBridge.installHook("native_lazy"), "unbound backup rejected");
            Assert.expectEq(0, NativeBridge.installLazyNativeWithoutBackup(),
                    "unbound hook without backup");
            try {
                Assert.expectEq(Targets.SENTINEL_INT, Targets.nativeLazyAdd(2, 3),
                        "unbound hooked");
            } finally {
                Assert.expectEq(0, NativeBridge.uninstallHook("native_lazy"));
            }
            Assert.expectEq(5, Targets.nativeLazyAdd(2, 3), "post unbound unhook");
            NativeBridge.installOrSkip("native_lazy");
            try {
                Assert.expectEq(Targets.SENTINEL_INT, Targets.nativeLazyAdd(2, 3), "hooked");
                Assert.expectEq(5, NativeBridge.invokeLazyNativeBackup(), "backup");
            } finally {
                NativeBridge.uninstallHook("native_lazy");
            }
            Assert.expectEq(5, Targets.nativeLazyAdd(2, 3), "post");
        });

        r.add(CAT, "interface_default_method", () -> {
            Targets.UsesDefault u = new Targets.UsesDefault();
            Assert.expectEq("default-greet", u.defaultGreet(), "pre");
            NativeBridge.installOrSkip("interface_default");
            String hookedResult;
            try {
                hookedResult = u.defaultGreet();
                Assert.expectEq("default-greet", NativeBridge.invokeBackupStringNoArg(
                        "interface_default", u), "backup");
            } finally {
                NativeBridge.uninstallHook("interface_default");
            }
            Assert.expectEq(Targets.SENTINEL_STRING, hookedResult, "hooked default");
            Assert.expectEq("default-greet", u.defaultGreet(), "post");
            Assert.expectEq("default-greet", NativeBridge.invokeBackupStringNoArg(
                    "interface_default", u), "backup after unhook");
        });

        r.add(CAT, "interface_default_reflected_rejected", () -> {
            java.lang.reflect.Method method = Targets.DefaultGreeter.class
                    .getDeclaredMethod("defaultGreet");
            int status = NativeBridge.installHookOnReflected("interface_default", method);
            Assert.expectEq(NativeBridge.STATUS_UNSUPPORTED_TARGET, status,
                    "reflected default requires a concrete class");
            Assert.expectEq("default-greet", new Targets.UsesDefault().defaultGreet(),
                    "failed install leaves dispatch intact");
        });

        r.add(CAT, "interface_default_inherited", () -> {
            Targets.DefaultChild child = new Targets.DefaultChild();
            Assert.expectEq("default-greet", child.defaultGreet(), "pre");
            NativeBridge.installOrSkip("interface_default_inherited");
            try {
                Assert.expectEq(Targets.SENTINEL_STRING, child.defaultGreet(), "hooked child");
            } finally {
                Assert.expectEq(0, NativeBridge.uninstallHook("interface_default_inherited"));
            }
            Assert.expectEq("default-greet", child.defaultGreet(), "post");
        });

        r.add(CAT, "interface_default_multiple", () -> {
            Targets.UsesMultipleDefaults target = new Targets.UsesMultipleDefaults();
            Assert.expectEq("first-default", target.firstDefault(), "pre first");
            Assert.expectEq("second-default", target.secondDefault(), "pre second");
            Assert.expectEq("own4", target.ownMethod(), "pre own");
            NativeBridge.installOrSkip("interface_default_multiple");
            try {
                Assert.expectEq("first-default", target.firstDefault(), "first unaffected");
                Assert.expectEq(Targets.SENTINEL_STRING, target.secondDefault(), "second hooked");
                Assert.expectEq("own4", target.ownMethod(), "own unaffected");
            } finally {
                Assert.expectEq(0, NativeBridge.uninstallHook("interface_default_multiple"));
            }
            Assert.expectEq("second-default", target.secondDefault(), "post second");
        });

        r.add(CAT, "interface_default_typed_backup", () -> {
            Targets.UsesDefault target = new Targets.UsesDefault();
            Assert.expectEq("default-greet", NativeBridge.typedDefaultRoundTrip(target),
                    "typed backup and duplicate install");
            Assert.expectEq("default-greet", target.defaultGreet(), "post");
        });

        r.add(CAT, "interface_default_replace", () -> {
            Targets.UsesDefault target = new Targets.UsesDefault();
            NativeBridge.installOrSkip("interface_default");
            try {
                Assert.expectEq(0, NativeBridge.replaceDefaultHook(), "replace status");
                Assert.expectEq("<alternate>", target.defaultGreet(), "replacement");
                Assert.expectEq("default-greet", NativeBridge.invokeBackupStringNoArg(
                        "interface_default", target), "backup after replace");
            } finally {
                Assert.expectEq(0, NativeBridge.uninstallHook("interface_default"));
            }
            Assert.expectEq("default-greet", target.defaultGreet(), "post");
        });

        r.add(CAT, "parent_child_polymorphism", () -> {
            Targets.Parent p = new Targets.Parent();
            Targets.Child  c = new Targets.Child();
            Assert.expectEq("Parent", p.describe(), "pre parent");
            Assert.expectEq("Child",  c.describe(), "pre child");

            // Hook the CHILD's slot, parent unaffected.
            NativeBridge.installOrSkip("child_describe");
            try {
                Assert.expectEq("Parent", p.describe(), "parent unaffected");
                Assert.expectEq(Targets.SENTINEL_STRING, c.describe(), "child hooked");
            } finally {
                NativeBridge.uninstallHook("child_describe");
            }
            Assert.expectEq("Parent", p.describe(), "post parent");
            Assert.expectEq("Child",  c.describe(), "post child");
        });
    }

    public static void registerLongLivedCopiedDiagnostic(TestRunner r) {
        r.add(CAT, "long_lived_copied_default", 20_000, () -> {
            Targets.UsesMultipleDefaults target = new Targets.UsesMultipleDefaults();
            NativeBridge.installOrSkip("interface_default_multiple");
            try {
                Assert.expectEq(Targets.SENTINEL_STRING, target.secondDefault());
                Thread.sleep(8_000);
                Assert.expectEq(Targets.SENTINEL_STRING, target.secondDefault());
            } finally {
                NativeBridge.uninstallHook("interface_default_multiple");
            }
        });
    }

    public static void registerDefaultDispatchDiagnostics(TestRunner r) {
        r.add(CAT, "interface_default_dispatch_paths", () -> {
            Targets.UsesDefault target = new Targets.UsesDefault();
            NativeBridge.installOrSkip("interface_default");
            try {
                String direct;
                try {
                    direct = target.defaultGreet();
                } catch (Throwable error) {
                    direct = error.getClass().getSimpleName();
                }
                String reflected;
                try {
                    reflected = (String) Targets.UsesDefault.class
                            .getMethod("defaultGreet").invoke(target);
                } catch (Throwable error) {
                    reflected = error.getClass().getSimpleName();
                }
                String nativePaths = NativeBridge.defaultDispatchPaths(target);
                android.util.Log.i("arthook-test", "default-dispatch direct=" + direct
                        + " reflected=" + reflected + " declared="
                        + java.util.Arrays.toString(Targets.UsesDefault.class.getDeclaredMethods())
                        + " " + nativePaths);
            } finally {
                NativeBridge.uninstallHook("interface_default");
            }
        });
    }
}

#!/usr/bin/env qore
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# run by test/jni-classpath-lookup-hardening.qtest in a UTF-8 locale and with a temporary directory of its own; the
# arguments are the case and the root of the test tree.  It prints "result: <case>: OK", the values found, or
# "result: skipped: <reason>" if the JVM's file names are not in UTF-8
#
# A sandbox that restricts the filesystem or the network refuses jni, which enforces neither, to the code that it
# governs (qore#7832).  With a Qore library that has the uncontrolled API restriction classes, the host takes the class
# loader of each sandboxed Program before its sandbox is set and makes the Java calls through it: the entries that the
# host's commands add for the Program are bound to its policy, which the lookups and the compiler copies of the class
# loader apply.  The calls that only the restricted code can make (a policy that it captures, and the additions under
# such a policy) print the refusal instead.

%modern
%no-child-restrictions
%prepend-module-path "${SCRIPT_DIR}/../build"
%requires jni
%module-cmd(jni) add-relative-classpath qore-jni-test.jar
%module-cmd(jni) add-relative-classpath ../build/qore-jni-compiler.jar
%module-cmd(jni) import org.qore.jni.test.ClasspathLookupProbe
%module-cmd(jni) import java.util.concurrent.atomic.AtomicReference

const TenantSource = "%modern
%requires jni
%module-cmd(jni) import org.qore.jni.test.ClasspathLookupProbe
object sub own_loader() {
    return get_class_loader();
}
string sub lookup(string op, string name) {
    return ClasspathLookupProbe::lookup(get_class_loader(), op, name);
}
string sub locations_hold(string rel) {
    return ClasspathLookupProbe::locationsHold(get_class_loader(), \"\", rel);
}
string sub end_copy(string dir, int at, int limit) {
    return ClasspathLookupProbe::endCopyDuringMake(get_class_loader(), dir, at, limit);
}
string sub detached_limit(string dir) {
    return ClasspathLookupProbe::detachedLimit(get_class_loader(), dir);
}
object sub capture_policy() {
    return ClasspathLookupProbe::capturePolicy();
}
string sub removal_failure(string dir, string scenario) {
    return ClasspathLookupProbe::removalFailure(get_class_loader(), dir, scenario);
}
string sub copy_outcome() {
    return ClasspathLookupProbe::copyOutcome(get_class_loader());
}
string sub root_refusals() {
    return ClasspathLookupProbe::rootRefusals(get_class_loader());
}
string sub blocked_recovery(string scenario) {
    return ClasspathLookupProbe::blockedRecovery(get_class_loader(), scenario);
}
string sub compiler_cleanup() {
    return ClasspathLookupProbe::compilerCleanupContained(get_class_loader());
}
string sub program_switch() {
    return ClasspathLookupProbe::programSwitchBudget(get_class_loader());
}
string sub end_with_error(string dir, string mode) {
    return ClasspathLookupProbe::endCopiesWithError(get_class_loader(), dir, mode);
}
string sub compile_ending(string key, int at, string source) {
    return ClasspathLookupProbe::compileWhileEnding(get_class_loader(), key, at, source);
}
string sub hold_derived(string dir) {
    return ClasspathLookupProbe::holdDerived(get_class_loader(), dir);
}
int sub program_ptr() {
    return ClasspathLookupProbe::programPtr(get_class_loader());
}
int sub hold_copies(int max) {
    return ClasspathLookupProbe::holdCopies(get_class_loader(), max);
}
";

#! the directory entries of the \"ending\" directory of the test tree
const EndingEntries = 5;
#! the compiler copies that a Program can hold at once
const MaxOutstandingCopies = 32;
#! the refusal of a copy over the limit of the copies of a Program
const LimitRefusal = "the Program has as many compiler classpath copies as it can have at the same time";
#! the refusal of a copy from the closed budget of a Program that has ended
const EndedRefusal = "the Program of the class loader has ended";
#! the refusal of a copy in a temporary directory that other users can change
const TempRefusal = "the JVM's temporary directory can be changed by other users, or it or the JVM's user ID cannot "
    "be verified, so a private compiler classpath copy cannot be made";
#! how many new Programs are tried for one at the address of a Program that has ended
const AddressTries = 64;

const EntriesProp = "qore.jni.compiler.maxEntries";
const EncodingProp = "sun.jnu.encoding";
#! a system property that the Kotlin compiler reads while it runs, after its classpath has been made
const CompilerProp = "kotlin.environment.keepalive";

list<string> sub module_dirs() {
    list<string> rv = (get_script_dir() + "/../build", get_script_dir() + "/../qlib");
    rv += map $1, (ENV.QORE_MODULE_DIR ?? "").split(PathSep), $1.val();
    *string fn = get_module_hash().jni.filename;
    if (fn) {
        rv += dirname(fn);
    }
    return rv;
}

SandboxManager sub get_policy(string root, list<string> dirs) {
    SandboxManager sm();
    sm.setUncontrolledApiPolicy(True);
    sm.setFilesystemDefaultPolicy(False);
    foreach string d in (dirs) {
        sm.addFilesystemAllowedPath(root + "/" + d, QSEC_READ);
    }
    foreach string d in (module_dirs()) {
        sm.addFilesystemAllowedPath(d, QSEC_READ);
    }
    sm.addFilesystemDeniedPath(root + "/allowed/denied");
    return sm;
}

#! the refusal of jni to code that a sandbox restricting the filesystem or the network governs (qore#7832)
const JniRefused = "^INVALID-FUNCTION-ACCESS: the sandbox that governs the calling code restricts "
    "(FILESYSTEM \\(PO_NO_FILESYSTEM\\)(, NETWORK \\(PO_NO_NETWORK\\))?|NETWORK \\(PO_NO_NETWORK\\)), "
    "which uncontrolled API (function|method) '.*' does not enforce \\(qore#7832\\)$";

#! the class loaders of the sandboxed Programs, by Program ID, which the host uses (qore#7832)
hash<string, object> loaders;

#! returns True if the Qore library refuses the uncontrolled APIs that do not enforce a restriction class that a
#! sandbox restricts (qore#7832)
bool sub has_uncontrolled_api_restriction_classes() {
    foreach hash<auto> opt in (get_qore_option_list()) {
        if (opt.constant == "HAVE_UNCONTROLLED_API_RESTRICTION_CLASSES") {
            return opt.value;
        }
    }
    return False;
}

#! sets the sandbox of the Program; every sandbox here restricts the filesystem or the network, unless \a open
/** With a Qore library that has the uncontrolled API restriction classes, the host takes the class loader of the
    Program first, as the Program's code is refused jni then (qore#7832)
*/
sub set_sandbox(Program p, SandboxManager sm, *bool open) {
    if (!open && has_uncontrolled_api_restriction_classes()) {
        # wrapped again by the host's classes, as the methods of the Program's classes are refused to the host
        loaders{p.getProgramId()} = (new AtomicReference(p.callFunction("own_loader"))).get();
    }
    p.setSandboxManager(sm);
}

#! calls a function of the tenant code, or makes the same Java call as the host for a sandboxed Program
/** Code that a sandbox restricting the filesystem or the network governs is refused jni (qore#7832); the calls that
    the host makes through the Program's class loader apply the policy bound to its entries
*/
auto sub call(Program p, string func, ...) {
    *object l = loaders{p.getProgramId()};
    if (!l) {
        return p.callFunctionArgs(func, argv);
    }
    switch (func) {
        case "own_loader": return l;
        case "lookup": return ClasspathLookupProbe::lookup(l, argv[0], argv[1]);
        case "locations_hold": return ClasspathLookupProbe::locationsHold(l, "", argv[0]);
        case "end_copy": return ClasspathLookupProbe::endCopyDuringMake(l, argv[0], argv[1], argv[2]);
        case "copy_outcome": return ClasspathLookupProbe::copyOutcome(l);
        case "root_refusals": return ClasspathLookupProbe::rootRefusals(l);
        case "blocked_recovery": return ClasspathLookupProbe::blockedRecovery(l, argv[0]);
        case "compiler_cleanup": return ClasspathLookupProbe::compilerCleanupContained(l);
        case "program_switch": return ClasspathLookupProbe::programSwitchBudget(l);
        case "hold_derived": return ClasspathLookupProbe::holdDerived(l, argv[0]);
        case "program_ptr": return ClasspathLookupProbe::programPtr(l);
        case "hold_copies": return ClasspathLookupProbe::holdCopies(l, argv[0]);
    }
    throw "TEST-ERROR", sprintf("the host has no form of %y", func);
}

#! returns "OK" if the code of the Program is refused the function, as jni is refused to it (qore#7832), or what
#! was returned or raised
string sub jni_refusal(Program p, string func, ...) {
    try {
        auto rv = p.callFunctionArgs(func, argv);
        return sprintf("called: %y", rv);
    } catch (hash<ExceptionInfo> ex) {
        string rv = ex.err + ": " + ex.desc;
        return regex(rv, JniRefused) ? "OK" : rv;
    }
}

Program sub new_program(SandboxManager sm, string classpath, *bool open) {
    Program p(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS);
    p.parse(TenantSource, "tenant");
    set_sandbox(p, sm, open);
    p.issueModuleCmd("jni", "add-classpath " + classpath);
    return p;
}

sub result(string name, auto expected, auto found) {
    printf("result: %s: %s\n", name, expected == found ? "OK" : sprintf("expected %y, found %y", expected, found));
}

sub write_file(string path, string data) {
    File f();
    f.open2(path, O_CREAT | O_WRONLY | O_TRUNC, 0600);
    f.write(data);
    f.close();
}

#! a real path that the file name encoding cannot represent is denied
sub lossy_case(string root) {
    string lossy = root + "/bytes/" + binary_to_string(<64656eff>, "UTF-8");
    mkdir(lossy, 0700);
    on_exit rmdir(lossy);
    write_file(lossy + "/s.txt", "denied");
    on_exit unlink(lossy + "/s.txt");
    symlink(lossy + "/s.txt", root + "/allowed/bytes-link.txt");
    on_exit unlink(root + "/allowed/bytes-link.txt");
    SandboxManager sm = get_policy(root, ("allowed", "bytes"));
    sm.addFilesystemDeniedPath(lossy);
    Program p = new_program(sm, root + "/allowed");
    result("lossy", "missing", call(p, "lookup", "getResource", "bytes-link.txt"));
}

#! a class with a non-ASCII name from a later entry has the location of that entry
sub non_ascii_case(string root) {
    Program p = new_program(get_policy(root, ("allowed", "second")), root + "/allowed:" + root + "/second");
    string location = call(p, "lookup", "location", "denied.Bóth");
    result("nonascii", True, location =~ /\/second\/$/);
}

#! the file name encoding is fixed at startup
sub charset_case(string root) {
    string dir = root + "/allowed/dé";
    mkdir(dir, 0700);
    on_exit rmdir(dir);
    write_file(dir + "/n.txt", "denied");
    on_exit unlink(dir + "/n.txt");
    SandboxManager sm = get_policy(root, ("allowed",));
    sm.addFilesystemDeniedPath(dir);
    Program p = new_program(sm, root + "/allowed");
    result("charset before", "missing", call(p, "lookup", "getResource", "dé/n.txt"));
    ClasspathLookupProbe::setProperty(EncodingProp, "ISO-8859-1");
    on_exit ClasspathLookupProbe::setProperty(EncodingProp, "UTF-8");
    result("charset jdk", True, ClasspathLookupProbe::pathExists(dir + "/n.txt"));
    result("charset", "missing", call(p, "lookup", "getResource", "dé/n.txt"));
}

#! a compiler copy that goes over a limit leaves nothing
sub budget_case(string root) {
    Program p = new_program(get_policy(root, ("links",)), root + "/links/l0");
    ClasspathLookupProbe::setProperty(EntriesProp, "1000");
    on_exit ClasspathLookupProbe::setProperty(EntriesProp, NOTHING);
    result("budget refused", "refused: IOException", call(p, "locations_hold", "x.class"));
    result("budget", 0, ClasspathLookupProbe::copyDirectories());
}

#! a copy that is ended at each step of making it leaves nothing, and returns its charges once
sub end_copy_case(string root, string label) {
    # the derived class loader and its parent each have the directory on their classpath
    int entries = EndingEntries * 2;
    for (int at = 1; at <= entries; ++at) {
        Program p = new_program(get_policy(root, ("ending",)), root + "/ending");
        result(sprintf("%s at %d", label, at), "clean", call(p, "end_copy", root + "/ending", at, entries));
    }
}

#! returns a sandboxed Program with no classpath of its own
Program sub new_empty_program(SandboxManager sm) {
    Program p(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS);
    p.parse(TenantSource, "tenant");
    set_sandbox(p, sm);
    return p;
}

#! a derived class loader stays under the limits of its Program, and its copies end with the Program
sub detached_case(string root) {
    Program p = new_empty_program(get_policy(root, ("ending",)));
    if (loaders{p.getProgramId()}) {
        # the sandbox restricts the filesystem, so its code cannot capture its policy for Java, nor add the entries of
        # its derived class loaders (qore#7832)
        result("detached policy capture refused", "OK", jni_refusal(p, "capture_policy"));
        result("detached limit refused", "OK", jni_refusal(p, "detached_limit", root + "/ending"));
        return;
    }
    object policy = call(p, "capture_policy");
    result("detached limit", sprintf("held %d; another refused: %s", MaxOutstandingCopies, LimitRefusal),
        call(p, "detached_limit", root + "/ending"));
    string copy = ClasspathLookupProbe::lastKeptCopy();
    result("detached held", True, is_dir(copy));
    delete p;
    result("detached removed", False, is_dir(copy));
    result("detached new copy", "refused: " + EndedRefusal, ClasspathLookupProbe::detachedCopy());
    result("detached new guard", "refused: " + EndedRefusal,
        ClasspathLookupProbe::copyWithNewGuard(policy, root + "/ending"));
}

#! an error while a copy is removed does not stop the removal of the others or lose a charge
sub removal_error_case(string root) {
    foreach string mode in ("close", "abort", "program", "close-program") {
        Program p = new_empty_program(get_policy(root, ("ending",)));
        if (loaders{p.getProgramId()}) {
            # the sandbox restricts the filesystem, so its code cannot add the entries of its derived class loaders
            # (qore#7832)
            result("removal-error " + mode + " refused", "OK", jni_refusal(p, "end_with_error", root + "/ending",
                mode));
            continue;
        }
        result("removal-error " + mode, "clean", call(p, "end_with_error", root + "/ending", mode));
    }
    result("removal-error left", 0, ClasspathLookupProbe::copyDirectories());
}

#! a removal that really fails, a retry that touches nothing unless the private parent verifies, and the report of a
#! failure
sub removal_failure_case(string root) {
    foreach string scenario in ("confirmed", "during", "signal", "parent-replaced", "parent-mode", "parent-owner",
        "parent-link", "parent-handle", "root-final", "root-file", "root-unverified",
        "root-open-fails") {
        Program p = new_empty_program(get_policy(root, ("ending",)));
        if (loaders{p.getProgramId()}) {
            # the sandbox restricts the filesystem, so its code cannot add the entries of its derived class loaders
            # (qore#7832)
            result("removal-failure " + scenario + " refused", "OK", jni_refusal(p, "removal_failure",
                root + "/ending", scenario));
            continue;
        }
        result("removal-failure " + scenario, "clean", call(p, "removal_failure", root + "/ending", scenario));
    }
    result("removal-failure left", 0, ClasspathLookupProbe::copyDirectories());
}

#! a restricted copy is made only in a temporary directory that other users cannot change; other compiles make no copy
sub tmpdir_case(string root, string expected) {
    Program p = new_program(get_policy(root, ("ending",)), root + "/ending");
    result("tmpdir restricted", expected == "allowed" ? "copies=1" : TempRefusal, call(p, "copy_outcome"));
    result("tmpdir left", 0, ClasspathLookupProbe::copyDirectories());

    Program trusted(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS);
    trusted.parse(TenantSource, "trusted");
    trusted.issueModuleCmd("jni", "add-classpath " + root + "/ending");
    result("tmpdir trusted", "copies=0", call(trusted, "copy_outcome"));

    SandboxManager open();
    open.setUncontrolledApiPolicy(True);
    open.setFilesystemDefaultPolicy(True);
    # the sandbox restricts nothing: a sandbox that restricts the network refuses jni (qore#7832), and one that does
    # not set the bind policy restricts the network (qore#9158)
    open.setNetworkDefaultPolicy(True);
    if (open.hasCallableMethod("setNetworkBindDefaultPolicy")) {
        call_object_method(open, "setNetworkBindDefaultPolicy", True);
    }
    Program permissive = new_program(open, root + "/ending", True);
    result("tmpdir permissive", "copies=0", call(permissive, "copy_outcome"));
    result("tmpdir none left", 0, ClasspathLookupProbe::copyDirectories());
}

#! the temporary directory is checked again when a private parent that exists is used for a new copy
sub tmpdir_reuse_case(string root, string tmp) {
    Program p = new_program(get_policy(root, ("ending",)), root + "/ending");
    string held = call(p, "hold_derived", root + "/ending");
    result("reuse held", True, is_dir(held));
    result("reuse safe", "copies=1", call(p, "copy_outcome"));
    chmod(tmp, 0777);
    {
        on_exit chmod(tmp, 0700);
        result("reuse refused", TempRefusal, call(p, "copy_outcome"));
        result("reuse keeps the held copy", True, is_dir(held));
    }
    result("reuse safe again", "copies=1", call(p, "copy_outcome"));
    delete p;
    result("reuse left", 0, ClasspathLookupProbe::copyDirectories());
}

#! the temporary directory must be owned by the JVM's numeric UID or by root, when a parent is created and when it is
#! reused
sub tmpdir_owner_case(string root, string tmp) {
    Program p = new_program(get_policy(root, ("ending",)), root + "/ending");
    result("owner JVM user", "copies=1", call(p, "copy_outcome"));
    string held = call(p, "hold_derived", root + "/ending");
    {
        ClasspathLookupProbe::setUnexpectedTempOwner(tmp);
        on_exit ClasspathLookupProbe::restoreTempOwner(tmp);
        result("owner refused on reuse", TempRefusal, call(p, "copy_outcome"));
        result("owner keeps the held copy", True, is_dir(held));
    }
    result("owner allowed again", "copies=1", call(p, "copy_outcome"));
    delete p;
    result("owner parent removed", 0, ClasspathLookupProbe::copyDirectories());

    Program q = new_program(get_policy(root, ("ending",)), root + "/ending");
    {
        ClasspathLookupProbe::setUnexpectedTempOwner(tmp);
        on_exit ClasspathLookupProbe::restoreTempOwner(tmp);
        result("owner refused at creation", TempRefusal, call(q, "copy_outcome"));
        result("owner nothing created", 0, ClasspathLookupProbe::copyDirectories());
    }
    {
        ClasspathLookupProbe::setUnknownJvmUid();
        on_exit ClasspathLookupProbe::restoreTempOwner(tmp);
        if (!ClasspathLookupProbe::hasSecureDirectoryStream()) {
            # with no secure directory stream, the empty private parent stays and is used again, judged by the UID
            # recorded when it was created; once it is gone, a new one must be created, which is refused
            result("owner unreadable JVM UID reuse", "copies=1", call(q, "copy_outcome"));
            result("owner empty parent removed", 1, ClasspathLookupProbe::removeEmptyParents());
        }
        result("owner unreadable JVM UID", TempRefusal, call(q, "copy_outcome"));
        # every entry, also an empty private parent, so a refused parent that stays is found too
        result("owner unreadable nothing created", 0, ClasspathLookupProbe::copyEntries());
    }
    result("owner by UID", "clean", ClasspathLookupProbe::uidRule(tmp));
    result("owner identity of a parent and a root", "clean", ClasspathLookupProbe::identityChecks(tmp));
    result("owner refused roots", "clean", call(q, "root_refusals"));
    result("owner allowed at the end", "copies=1", call(q, "copy_outcome"));
}

#! a private directory that takes no more copies recovers once it is empty or gone, and refuses until then
sub blocked_case(string root) {
    foreach string scenario in ("after-release", "parent-removed", "stays", "not-intact", "in-flight",
            "in-flight-empty", "in-flight-removed", "newroot-check", "discard-verifies") {
        Program p = new_program(get_policy(root, ("ending",)), root + "/ending");
        result("blocked " + scenario, "clean", call(p, "blocked_recovery", scenario));
    }
    result("blocked left", 0, ClasspathLookupProbe::copyDirectories());
}

#! a caller that a sandbox restricts only for the network makes no grant of the host: a bound policy stays
sub network_readd_case(string root) {
    SandboxManager net();
    net.setUncontrolledApiPolicy(True);
    net.setFilesystemDefaultPolicy(True);
    net.setNetworkDefaultPolicy(False);
    Program np = new_empty_program(net);
    if (loaders{np.getProgramId()}) {
        # the sandbox restricts the network, so its code cannot capture its policy, and no addition is made under it
        # (qore#7832)
        result("network-only policy capture refused", "OK", jni_refusal(np, "capture_policy"));
        # the control: code that no sandbox restricts can still make a grant of the host
        Program p = new_program(get_policy(root, ("allowed",)), root + "/allowed");
        result("readd host add", "ok", ClasspathLookupProbe::addPath(call(p, "own_loader"), root + "/allowed"));
        result("readd host grant", True, call(p, "lookup", "getResource", "denied/g.txt") != "missing");
        network_command_case(root, net);
        return;
    }
    object policy = call(np, "capture_policy");
    result("network-only policy", True, policy.restrictsNetwork() && !policy.restrictsFilesystem());

    foreach string route in ("addPath", "addPathOrig", "addURL", "addParentPathIntern", "resolved") {
        Program p = new_program(get_policy(root, ("allowed",)), root + "/allowed");
        result("readd before " + route, "missing", call(p, "lookup", "getResource", "denied/g.txt"));
        result("readd added " + route, "ok", ClasspathLookupProbe::addRouteUnder(policy,
            call(p, "own_loader"), route, root + "/allowed"));
        result("readd kept " + route, "missing", call(p, "lookup", "getResource", "denied/g.txt"));
    }

    # a wildcard re-add of a bound jar: the policy is read for each lookup, so it applies only if the entry kept it
    {
        string wdir = root + "/netwild";
        mkdir(wdir, 0700);
        ClasspathLookupProbe::writeJar(root + "/jars/src", wdir + "/w.jar", "");
        SandboxManager wsm = get_policy(root, ("netwild",));
        Program p = new_program(wsm, wdir + "/w.jar");
        result("readd before addWildcard", True,
            call(p, "lookup", "getResource", "denied/JB.class") != "missing");
        result("readd added addWildcard", "ok", ClasspathLookupProbe::addRouteUnder(policy,
            call(p, "own_loader"), "addWildcard", wdir + "/*.jar"));
        wsm.addFilesystemDeniedPath(wdir + "/w.jar");
        result("readd kept addWildcard", "missing", call(p, "lookup", "getResource", "denied/JB.class"));
    }

    # the control: code that no sandbox restricts can still make a grant of the host
    {
        Program p = new_program(get_policy(root, ("allowed",)), root + "/allowed");
        result("readd host add", "ok", ClasspathLookupProbe::addPath(call(p, "own_loader"), root + "/allowed"));
        result("readd host grant", True, call(p, "lookup", "getResource", "denied/g.txt") != "missing");
    }

    # a wildcard pattern is recorded only once its files are added
    {
        string pdir = root + "/netpattern";
        mkdir(pdir, 0700);
        mkdir(root + "/patsrc", 0700);
        mkdir(root + "/patsrc/pat", 0700);
        write_file(root + "/patsrc/pat/x.txt", "x");
        ClasspathLookupProbe::writeJar(root + "/patsrc", pdir + "/p1.jar", "");
        Program p = new_program(get_policy(root, ("allowed",)), root + "/allowed");
        object loader = call(p, "own_loader");
        # a second addition while the first one has not added the files yet adds them itself
        result("pattern concurrent", "found", ClasspathLookupProbe::entryStep(policy, loader, "pattern",
            pdir + "/*.jar", "pat/x.txt"));
        # a recorded pattern is skipped by such a caller, and added again by the host
        mkdir(root + "/patsrc2", 0700);
        mkdir(root + "/patsrc2/pat2", 0700);
        write_file(root + "/patsrc2/pat2/y.txt", "y");
        ClasspathLookupProbe::writeJar(root + "/patsrc2", pdir + "/p2.jar", "");
        result("pattern re-add", "ok", ClasspathLookupProbe::addRouteUnder(policy, loader, "addPath", pdir + "/*.jar"));
        result("pattern re-add skipped", "missing", call(p, "lookup", "getResource", "pat2/y.txt"));
        result("pattern host re-add", "ok", ClasspathLookupProbe::addPath(loader, pdir + "/*.jar"));
        result("pattern host re-add added", "found", call(p, "lookup", "getResource", "pat2/y.txt"));

        # an addition that fails is not recorded, so a retry adds the pattern
        string fdir = root + "/netpattern-fail";
        mkdir(fdir, 0700);
        ClasspathLookupProbe::writeJar(root + "/patsrc", fdir + "/bad.jar", "file://otherhost/x.jar");
        Program q = new_program(get_policy(root, ("allowed",)), root + "/allowed");
        object qloader = call(q, "own_loader");
        result("pattern failed", "refused", ClasspathLookupProbe::addRouteUnder(policy, qloader, "addPath",
            fdir + "/*.jar"));
        unlink(fdir + "/bad.jar");
        ClasspathLookupProbe::writeJar(root + "/patsrc", fdir + "/good.jar", "");
        result("pattern retry", "ok", ClasspathLookupProbe::addRouteUnder(policy, qloader, "addPath",
            fdir + "/*.jar"));
        result("pattern retry added", "found", call(q, "lookup", "getResource", "pat/x.txt"));
    }

    # a classpath that re-adds a bound entry and is then refused at a later entry, whose manifest names another host,
    # leaves the policy of the bound entry in place
    string dir = root + "/netjar";
    string jar = dir + "/n.jar";
    mkdir(dir, 0700);
    ClasspathLookupProbe::writeJar(root + "/jars/src", jar, "");
    ClasspathLookupProbe::writeJar(root + "/jars/src", dir + "/bad.jar", "file://otherhost/x.jar");
    SandboxManager sm = get_policy(root, ("netjar",));
    Program p = new_program(sm, jar);
    result("refused add found", True, call(p, "lookup", "getResource", "denied/JB.class") != "missing");
    result("refused add", "refused", ClasspathLookupProbe::addRouteUnder(policy, call(p, "own_loader"),
        "addPath", jar + PathSep + dir + "/bad.jar"));
    # the policy is read for each lookup: it still applies only if the entry kept it
    sm.addFilesystemDeniedPath(jar);
    result("refused add kept", "missing", call(p, "lookup", "getResource", "denied/JB.class"));

    # a global classpath of such a caller that is refused at a later entry adds nothing, as add-classpath does
    {
        Program q = new_program(get_policy(root, ("allowed",)), root + "/allowed");
        result("global all or nothing", "refused", ClasspathLookupProbe::addRouteUnder(policy,
            call(q, "own_loader"), "addParentPathIntern", root + "/jars/src" + PathSep + dir + "/bad.jar"));
        result("global all or nothing added", "missing", call(q, "lookup", "getResource", "denied/JB.class"));
    }

    # a global classpath of such a caller skips an entry that does not exist, as add-classpath does
    {
        Program q = new_program(get_policy(root, ("allowed",)), root + "/allowed");
        result("global missing entry", "ok", ClasspathLookupProbe::addRouteUnder(policy, call(q, "own_loader"),
            "addParentPathIntern", root + "/does-not-exist" + PathSep + root + "/jars/src"));
        result("global missing entry added", True,
            call(q, "lookup", "getResource", "denied/JB.class") != "missing");
    }

    network_command_case(root, net);
}

#! the global module commands check the location of each entry for a caller restricted only for the network, as
#! add-classpath does
sub network_command_case(string root, SandboxManager net) {
    string dir = root + "/netjar";
    if (!is_dir(dir)) {
        mkdir(dir, 0700);
        ClasspathLookupProbe::writeJar(root + "/jars/src", dir + "/bad.jar", "file://otherhost/x.jar");
    }
    foreach string cmd in ("add-classpath", "global-add-classpath") {
        Program g(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS);
        g.parse(TenantSource, "network-only");
        g.setSandboxManager(net);
        string err;
        try {
            g.issueModuleCmd("jni", cmd + " " + dir + "/bad.jar");
            err = "added";
        } catch (hash<ExceptionInfo> ex) {
            err = ex.err;
        }
        result("network-only " + cmd, "JNI-CLASSPATH-ERROR", err);
    }
}

#! an entry that a caller restricted only for the network adds below a bound entry does not end that entry's policy
sub network_nested_case(string root) {
    SandboxManager net();
    net.setUncontrolledApiPolicy(True);
    net.setFilesystemDefaultPolicy(True);
    net.setNetworkDefaultPolicy(False);
    Program np = new_empty_program(net);
    if (loaders{np.getProgramId()}) {
        # the sandbox restricts the network, so its code cannot capture its policy, and no entry is added under it
        # (qore#7832)
        result("network-only policy capture refused", "OK", jni_refusal(np, "capture_policy"));
        # the control: an entry that code no sandbox restricts adds below a bound entry is a grant of the host
        write_file(root + "/allowed/denied/nested.txt", "denied");
        Program p = new_program(get_policy(root, ("allowed",)), root + "/allowed");
        result("nested before host add", "missing", call(p, "lookup", "getResource", "nested.txt"));
        result("nested host add", "ok", ClasspathLookupProbe::addPath(call(p, "own_loader"),
            root + "/allowed/denied"));
        result("nested host grant", True, call(p, "lookup", "getResource", "nested.txt") != "missing");
        return;
    }
    object policy = call(np, "capture_policy");
    # a name that no other file of the test tree has
    write_file(root + "/allowed/denied/nested.txt", "denied");
    string jar_dir = root + "/allowed/denied/nested";
    mkdir(jar_dir, 0700);
    ClasspathLookupProbe::writeJar(root + "/jars/src", jar_dir + "/w.jar", "");

    foreach hash<auto> i in ((
            {"route": "addPath", "path": root + "/allowed/denied", "name": "nested.txt"},
            {"route": "addPathOrig", "path": root + "/allowed/denied", "name": "nested.txt"},
            {"route": "addURL", "path": root + "/allowed/denied", "name": "nested.txt"},
            {"route": "addParentPathIntern", "path": root + "/allowed/denied", "name": "nested.txt"},
            {"route": "resolved", "path": root + "/allowed/denied", "name": "nested.txt"},
            {"route": "addWildcard", "path": jar_dir + "/*.jar", "name": "denied/JB.class"},
            {"route": "addPath", "path": jar_dir + "/w.jar", "name": "denied/JB.class", "label": "addPath jar"})) {
        string label = i.label ?? i.route;
        Program p = new_program(get_policy(root, ("allowed",)), root + "/allowed");
        object loader = call(p, "own_loader");
        result("nested before " + label, "missing", call(p, "lookup", "getResource", i.name));
        result("nested added " + label, "ok", ClasspathLookupProbe::addRouteUnder(policy, loader, i.route, i.path));
        # through the nested entry and through the bound entry that contains it
        result("nested kept " + label, "missing", call(p, "lookup", "getResource", i.name));
        result("nested kept through the bound entry " + label, "missing",
            call(p, "lookup", "getResource", "denied/nested.txt"));
        # the parent class loader is searched too for the global route; its own entry is a plain one
        if (i.route == "addParentPathIntern") {
            result("nested kept in the derived loader " + label, "missing",
                ClasspathLookupProbe::lookup(ClasspathLookupProbe::derived(loader), "getResource", i.name));
        }
    }

    # an entry of such a caller that no bound entry contains is used as it is
    {
        Program p = new_program(get_policy(root, ("allowed",)), root + "/allowed");
        result("network-only own entry", "ok", ClasspathLookupProbe::addRouteUnder(policy,
            call(p, "own_loader"), "addPath", root + "/jars/src"));
        result("network-only own entry found", True,
            call(p, "lookup", "getResource", "denied/JB.class") != "missing");
    }

    # between the two steps of adding a new entry: a transparent entry is never seen as a grant, and a grant that such a
    # caller adds at the same time stays a grant
    {
        Program p = new_program(get_policy(root, ("allowed",)), root + "/allowed");
        result("nested step transparent", "missing", ClasspathLookupProbe::entryStep(policy,
            call(p, "own_loader"), "transparent", root + "/allowed/denied", "denied/nested.txt"));
    }
    {
        Program p = new_program(get_policy(root, ("allowed",)), root + "/allowed");
        result("nested step grant", "found", ClasspathLookupProbe::entryStep(policy, call(p, "own_loader"),
            "grant", root + "/allowed/denied", "nested.txt"));
    }
    {
        Program p = new_program(get_policy(root, ("allowed",)), root + "/allowed");
        result("nested step duplicate", "found", ClasspathLookupProbe::entryStep(policy, call(p, "own_loader"),
            "duplicate", root + "/allowed/denied", "nested.txt"));
    }

    # a wildcard pattern that such a caller added first, and that the host adds again: each jar that it matches is then a
    # grant of the host
    {
        Program p = new_program(get_policy(root, ("allowed",)), root + "/allowed");
        object loader = call(p, "own_loader");
        result("nested pattern added", "ok", ClasspathLookupProbe::addRouteUnder(policy, loader, "addPath",
            jar_dir + "/*.jar"));
        result("nested pattern transparent", "missing", call(p, "lookup", "getResource", "denied/JB.class"));
        result("nested pattern host add", "ok", ClasspathLookupProbe::addPath(loader, jar_dir + "/*.jar"));
        result("nested pattern host grant", "found", call(p, "lookup", "getResource", "denied/JB.class"));
    }

    # the control: an entry that code no sandbox restricts adds below a bound entry is a grant of the host
    {
        Program p = new_program(get_policy(root, ("allowed",)), root + "/allowed");
        result("nested host add", "ok", ClasspathLookupProbe::addPath(call(p, "own_loader"),
            root + "/allowed/denied"));
        result("nested host grant", True, call(p, "lookup", "getResource", "nested.txt") != "missing");
    }
}

#! a jar whose path holds the separator of a jar URL is not used below the entries of restricted code, as a
#! connection to its URLs would open another archive than the one that was judged
sub jar_separator_case(string root) {
    string dir = root + "/bang!";
    mkdir(dir, 0700);
    ClasspathLookupProbe::writeJar(root + "/jars/src", dir + "/b.jar", "");
    Program p = new_program(get_policy(root, ("allowed", "bang!")), dir + "/b.jar");
    result("jar separator", "missing", call(p, "lookup", "getResource", "denied/JB.class"));
    # the control: the same jar at a path without the separator is used
    mkdir(root + "/bang", 0700);
    ClasspathLookupProbe::writeJar(root + "/jars/src", root + "/bang/b.jar", "");
    Program q = new_program(get_policy(root, ("allowed", "bang")), root + "/bang/b.jar");
    result("jar separator control", True, call(q, "lookup", "getResource", "denied/JB.class") != "missing");
    # a jar that the host adds at such a path is a grant: it is used in a class loader with entries of restricted code
    Program h = new_program(get_policy(root, ("allowed",)), root + "/allowed");
    result("jar separator host add", "ok", ClasspathLookupProbe::addPath(call(h, "own_loader"), dir + "/b.jar"));
    result("jar separator host grant", True, call(h, "lookup", "getResource", "denied/JB.class") != "missing");
}

#! each new Program of a class loader has a budget of its own
sub program_switch_case(string root) {
    Program p = new_empty_program(get_policy(root, ("ending",)));
    result("program-switch", "own budgets", call(p, "program_switch"));
}

#! a compile whose Program ends while its classpath is made, or while the compiler runs
sub compile_end_case(string root) {
    list<string> homes = ();
    if (ENV.KOTLIN_HOME) {
        push homes, ENV.KOTLIN_HOME;
    }
    homes += ("/usr/share/qore/java/kotlin", "/opt/kotlin", "/opt/kotlinc", "/usr/share/kotlin", "/usr/lib/kotlin",
        "/usr/local/kotlin");
    *string home;
    foreach string h in (homes) {
        if (is_file(h + "/lib/kotlin-compiler.jar") && is_file(h + "/lib/kotlin-stdlib.jar")) {
            home = h;
            break;
        }
    }
    if (!home) {
        if (ENV.CI) {
            throw "KOTLIN-MISSING", "the Kotlin compiler JAR is required in CI for this test";
        }
        printf("result: skipped: the Kotlin compiler JAR is not available\n");
        return;
    }
    Program host(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS);
    host.loadModule("jni");
    map host.issueModuleCmd("jni", "global-add-classpath " + home + "/lib/" + $1),
        ("kotlin-compiler.jar", "kotlin-stdlib.jar");
    {
        Program p = new_program(get_policy(root, ("allowed",)), root + "/allowed");
        result("compile-end cleanup", "contained", call(p, "compiler_cleanup"));
    }
    string source = "class KEnd { fun f(x: pkg.Ok?) = x }\n";
    foreach hash<auto> i in ({"label": "copy", "key": EntriesProp}, {"label": "compiler", "key": CompilerProp}) {
        Program p = new_program(get_policy(root, ("allowed",)), root + "/allowed");
        if (loaders{p.getProgramId()}) {
            # the sandbox restricts the filesystem, so its code cannot compile, and the host's compile is not ended
            # with the Program (qore#7832)
            result("compile-end during " + i.label + " refused", "OK", jni_refusal(p, "compile_ending", i.key, 1,
                source));
            continue;
        }
        result("compile-end during " + i.label, "clean", call(p, "compile_ending", i.key, 1, source));
    }
}

#! the end of a Program ends a copy of a derived class loader, and a new Program has a full budget
sub program_end_case(string root) {
    Program p = new_program(get_policy(root, ("ending",)), root + "/ending");
    string copy = call(p, "hold_derived", root + "/ending");
    int old = call(p, "program_ptr");
    result("program-end held", True, is_dir(copy));
    delete p;
    result("program-end removed", False, is_dir(copy));
    *Program q;
    bool same = False;
    list<Program> others = ();
    for (int i = 0; i < AddressTries; ++i) {
        q = new_program(get_policy(root, ("ending",)), root + "/ending");
        if (call(q, "program_ptr") == old) {
            same = True;
            break;
        }
        push others, q;
    }
    printf("info: a new Program at the same address: %y\n", same);
    result("program-end budget", MaxOutstandingCopies, call(q, "hold_copies", MaxOutstandingCopies * 2));
}

string case_name = ARGV[0];
string root = ARGV[1];
# these cases do not depend on the encoding of file names
switch (case_name) {
    case "budget": budget_case(root); exit(0);
    case "end-close": end_copy_case(root, case_name); exit(0);
    case "program-end": program_end_case(root); exit(0);
    case "detached": detached_case(root); exit(0);
    case "removal-error": removal_error_case(root); exit(0);
    case "removal-failure": removal_failure_case(root); exit(0);
    case "program-switch": program_switch_case(root); exit(0);
    case "compile-end": compile_end_case(root); exit(0);
    case "tmpdir": tmpdir_case(root, ARGV[2]); exit(0);
    case "tmpdir-reuse": tmpdir_reuse_case(root, ARGV[2]); exit(0);
    case "tmpdir-owner": tmpdir_owner_case(root, ARGV[2]); exit(0);
    case "blocked": blocked_case(root); exit(0);
    case "network-readd": network_readd_case(root); exit(0);
    case "network-nested": network_nested_case(root); exit(0);
    case "jar-separator": jar_separator_case(root); exit(0);
}
if (ClasspathLookupProbe::fileNameEncoding() != "UTF-8") {
    printf("result: skipped: the file names of the JVM are in %s\n", ClasspathLookupProbe::fileNameEncoding());
    exit(0);
}
switch (case_name) {
    case "lossy": lossy_case(root); break;
    case "nonascii": non_ascii_case(root); break;
    case "charset": charset_case(root); break;
    default: throw "TEST-ERROR", sprintf("unknown case %y", case_name);
}

/*
    Copyright 2026 Qore Technologies, s.r.o.

    Prints, in base64, the bytecode of the Java classes in registration-check-child.q that declare or inherit a
    getClass() method that javac refuses, one class per line.  It needs the class-file API (java.lang.classfile, JDK
    24 and later), and it is not built with the module: run it with "java ImpostorGen.java".  The classes are made at
    class file version 61 (Java 17), so that every JDK that the module supports loads them.
*/

import java.lang.classfile.ClassBuilder;
import java.lang.classfile.ClassFile;
import java.lang.constant.ClassDesc;
import java.lang.constant.MethodTypeDesc;
import java.util.Base64;
import static java.lang.constant.ConstantDescs.*;

public class ImpostorGen {
    static final ClassDesc THREAD = ClassDesc.of("java.lang.Thread");

    // a public getClass() method with the descriptor, which returns a java.lang.Thread named like the registration
    // class
    static void withThreadGetClass(ClassBuilder cb, MethodTypeDesc desc) {
        cb.withMethodBody("getClass", desc, ClassFile.ACC_PUBLIC,
            c -> c.new_(THREAD).dup().ldc("org.qore.log4q.Log4qAppender$Registration")
                .invokespecial(THREAD, INIT_NAME, MethodTypeDesc.of(CD_void, CD_String)).areturn());
    }

    // a public constructor that calls the superclass's constructor
    static void withConstructor(ClassBuilder cb, ClassDesc superclass) {
        cb.withMethodBody(INIT_NAME, MTD_void, ClassFile.ACC_PUBLIC,
            c -> c.aload(0).invokespecial(superclass, INIT_NAME, MTD_void).return_());
    }

    // attach() and close() methods that do nothing
    static void withAttachAndClose(ClassBuilder cb) {
        cb.withMethodBody("attach", MethodTypeDesc.of(CD_void, ClassDesc.of("java.util.function.Consumer"),
            ClassDesc.of("java.lang.Runnable")), ClassFile.ACC_PUBLIC, c -> c.return_());
        cb.withMethodBody("close", MTD_void, ClassFile.ACC_PUBLIC, c -> c.return_());
    }

    // a final class with getClass() or getClass(int), which returns a java.lang.Thread named like the registration
    // class, and attach() and close() methods that do nothing
    static byte[] make(String name, boolean withParam) {
        MethodTypeDesc getClassDesc = withParam ? MethodTypeDesc.of(THREAD, CD_int) : MethodTypeDesc.of(THREAD);
        return ClassFile.of().build(ClassDesc.of(name), cb -> {
            cb.withVersion(ClassFile.JAVA_17_VERSION, 0);
            cb.withFlags(ClassFile.ACC_PUBLIC | ClassFile.ACC_FINAL | ClassFile.ACC_SUPER);
            cb.withSuperclass(CD_Object);
            withConstructor(cb, CD_Object);
            withThreadGetClass(cb, getClassDesc);
            withAttachAndClose(cb);
        });
    }

    // an interface with a default getClass() like the one of make()
    static byte[] makeIface(String name) {
        return ClassFile.of().build(ClassDesc.of(name), cb -> {
            cb.withVersion(ClassFile.JAVA_17_VERSION, 0);
            cb.withFlags(ClassFile.ACC_PUBLIC | ClassFile.ACC_INTERFACE | ClassFile.ACC_ABSTRACT);
            cb.withSuperclass(CD_Object);
            withThreadGetClass(cb, MethodTypeDesc.of(THREAD));
        });
    }

    // a final class that implements the interface, with attach() and close() methods that do nothing
    static byte[] makeImpl(String name, String iface) {
        return ClassFile.of().build(ClassDesc.of(name), cb -> {
            cb.withVersion(ClassFile.JAVA_17_VERSION, 0);
            cb.withFlags(ClassFile.ACC_PUBLIC | ClassFile.ACC_FINAL | ClassFile.ACC_SUPER);
            cb.withSuperclass(CD_Object);
            cb.withInterfaceSymbols(ClassDesc.of(iface));
            withConstructor(cb, CD_Object);
            withAttachAndClose(cb);
        });
    }

    // a public class that is not final, with a public constructor and a getClass() like the one of make()
    static byte[] makeBase(String name) {
        return ClassFile.of().build(ClassDesc.of(name), cb -> {
            cb.withVersion(ClassFile.JAVA_17_VERSION, 0);
            cb.withFlags(ClassFile.ACC_PUBLIC | ClassFile.ACC_SUPER);
            cb.withSuperclass(CD_Object);
            withConstructor(cb, CD_Object);
            withThreadGetClass(cb, MethodTypeDesc.of(THREAD));
        });
    }

    // a final subclass of the class of makeBase(), which inherits its getClass(), with attach() and close() methods
    // that do nothing
    static byte[] makeSub(String name, String superclass) {
        ClassDesc sup = ClassDesc.of(superclass);
        return ClassFile.of().build(ClassDesc.of(name), cb -> {
            cb.withVersion(ClassFile.JAVA_17_VERSION, 0);
            cb.withFlags(ClassFile.ACC_PUBLIC | ClassFile.ACC_FINAL | ClassFile.ACC_SUPER);
            cb.withSuperclass(sup);
            withConstructor(cb, sup);
            withAttachAndClose(cb);
        });
    }

    public static void main(String[] args) {
        System.out.println(Base64.getEncoder().encodeToString(make("org.qore.log4q.test.Impostor", false)));
        System.out.println(Base64.getEncoder().encodeToString(make("org.qore.log4q.test.ParamImpostor", true)));
        System.out.println(Base64.getEncoder().encodeToString(makeIface("org.qore.log4q.test.ImpostorIface")));
        System.out.println(Base64.getEncoder().encodeToString(makeImpl("org.qore.log4q.test.IfaceImpostor",
            "org.qore.log4q.test.ImpostorIface")));
        System.out.println(Base64.getEncoder().encodeToString(makeBase("org.qore.log4q.test.SuperBase")));
        System.out.println(Base64.getEncoder().encodeToString(makeSub("org.qore.log4q.test.SuperImpostor",
            "org.qore.log4q.test.SuperBase")));
    }
}

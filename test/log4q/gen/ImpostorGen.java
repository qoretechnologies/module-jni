/*
    Copyright 2026 Qore Technologies, s.r.o.

    Prints, in base64, the bytecode of the Java classes in registration-check-child.q that declare a getClass()
    method that javac refuses, one class per line.  It needs the class-file API (java.lang.classfile, JDK 24 and
    later), and it is not built with the module: run it with "java ImpostorGen.java".  The classes are made at class
    file version 61 (Java 17), so that every JDK that the module supports loads them.
*/

import java.lang.classfile.ClassFile;
import java.lang.constant.ClassDesc;
import java.lang.constant.MethodTypeDesc;
import java.util.Base64;
import static java.lang.constant.ConstantDescs.*;

public class ImpostorGen {
    // a final class with getClass() or getClass(int), which returns a java.lang.Thread named like the registration
    // class, and attach() and close() methods that do nothing
    static byte[] make(String name, boolean withParam) {
        ClassDesc self = ClassDesc.of(name);
        ClassDesc thread = ClassDesc.of("java.lang.Thread");
        MethodTypeDesc getClassDesc = withParam ? MethodTypeDesc.of(thread, CD_int) : MethodTypeDesc.of(thread);
        return ClassFile.of().build(self, cb -> {
            cb.withVersion(ClassFile.JAVA_17_VERSION, 0);
            cb.withFlags(ClassFile.ACC_PUBLIC | ClassFile.ACC_FINAL | ClassFile.ACC_SUPER);
            cb.withSuperclass(CD_Object);
            cb.withMethodBody(INIT_NAME, MTD_void, ClassFile.ACC_PUBLIC,
                c -> c.aload(0).invokespecial(CD_Object, INIT_NAME, MTD_void).return_());
            cb.withMethodBody("getClass", getClassDesc, ClassFile.ACC_PUBLIC,
                c -> c.new_(thread).dup().ldc("org.qore.log4q.Log4qAppender$Registration")
                    .invokespecial(thread, INIT_NAME, MethodTypeDesc.of(CD_void, CD_String)).areturn());
            cb.withMethodBody("attach", MethodTypeDesc.of(CD_void, ClassDesc.of("java.util.function.Consumer"),
                ClassDesc.of("java.lang.Runnable")), ClassFile.ACC_PUBLIC, c -> c.return_());
            cb.withMethodBody("close", MTD_void, ClassFile.ACC_PUBLIC, c -> c.return_());
        });
    }

    // an interface with a default getClass() like the one of make()
    static byte[] makeIface(String name) {
        ClassDesc thread = ClassDesc.of("java.lang.Thread");
        return ClassFile.of().build(ClassDesc.of(name), cb -> {
            cb.withVersion(ClassFile.JAVA_17_VERSION, 0);
            cb.withFlags(ClassFile.ACC_PUBLIC | ClassFile.ACC_INTERFACE | ClassFile.ACC_ABSTRACT);
            cb.withSuperclass(CD_Object);
            cb.withMethodBody("getClass", MethodTypeDesc.of(thread), ClassFile.ACC_PUBLIC,
                c -> c.new_(thread).dup().ldc("org.qore.log4q.Log4qAppender$Registration")
                    .invokespecial(thread, INIT_NAME, MethodTypeDesc.of(CD_void, CD_String)).areturn());
        });
    }

    // a final class that implements the interface, with attach() and close() methods that do nothing
    static byte[] makeImpl(String name, String iface) {
        return ClassFile.of().build(ClassDesc.of(name), cb -> {
            cb.withVersion(ClassFile.JAVA_17_VERSION, 0);
            cb.withFlags(ClassFile.ACC_PUBLIC | ClassFile.ACC_FINAL | ClassFile.ACC_SUPER);
            cb.withSuperclass(CD_Object);
            cb.withInterfaceSymbols(ClassDesc.of(iface));
            cb.withMethodBody(INIT_NAME, MTD_void, ClassFile.ACC_PUBLIC,
                c -> c.aload(0).invokespecial(CD_Object, INIT_NAME, MTD_void).return_());
            cb.withMethodBody("attach", MethodTypeDesc.of(CD_void, ClassDesc.of("java.util.function.Consumer"),
                ClassDesc.of("java.lang.Runnable")), ClassFile.ACC_PUBLIC, c -> c.return_());
            cb.withMethodBody("close", MTD_void, ClassFile.ACC_PUBLIC, c -> c.return_());
        });
    }

    public static void main(String[] args) {
        System.out.println(Base64.getEncoder().encodeToString(make("org.qore.log4q.test.Impostor", false)));
        System.out.println(Base64.getEncoder().encodeToString(make("org.qore.log4q.test.ParamImpostor", true)));
        System.out.println(Base64.getEncoder().encodeToString(makeIface("org.qore.log4q.test.ImpostorIface")));
        System.out.println(Base64.getEncoder().encodeToString(makeImpl("org.qore.log4q.test.IfaceImpostor",
            "org.qore.log4q.test.ImpostorIface")));
    }
}

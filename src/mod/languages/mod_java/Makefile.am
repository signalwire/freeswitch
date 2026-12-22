include $(top_srcdir)/build/modmake.rulesam
MODNAME=mod_java

mod_LTLIBRARIES = mod_java.la
mod_java_la_SOURCES  = mod_java.cpp freeswitch_java.cpp switch_swig_wrap.cpp modjava.c
mod_java_la_CFLAGS   = $(AM_CFLAGS)
mod_java_la_CPPFLAGS = $(JAVA_FLAGS) $(AM_CPPFLAGS)
mod_java_la_LIBADD   = $(switch_builddir)/libfreeswitch.la
mod_java_la_LDFLAGS  = -avoid-version -module -no-undefined -shared

# Without -fno-strict-aliasing, g++ generates invalid code for Java_org_freeswitch_freeswitchJNI_SWIGJavaSessionUpcast, which segfaults
mod_java_la_CFLAGS  += $(JAVA_FLAGS) -fno-strict-aliasing

# javac and jar get every file named and are never left to list a directory.
# A 32-bit JDK without large file support (Debian bookworm armhf) fails to list
# a directory whose inode number does not fit in 32 bits: javac -sourcepath
# stops with EOVERFLOW, and jar -C silently writes a jar without the classes.
CLASSES=src/org/freeswitch/Launcher.java \
	src/org/freeswitch/HangupHook.java \
	src/org/freeswitch/DTMFCallback.java \
	src/org/freeswitch/FreeswitchScript.java \
	src/org/freeswitch/Event.java \
	src/org/freeswitch/StateHandler.java \
	src/org/freeswitch/swig/*

BUILT_SOURCES=classes freeswitch.jar

classes:
	mkdir -p classes
	javac -d classes $(CLASSES)
freeswitch.jar: classes
	cd classes && jar cf ../freeswitch.jar $$(find org -name '*.class')

reswig:
	rm -f switch_swig_wrap.cpp
	swig -java -c++ -I../../../include -package org.freeswitch.swig -outdir src/org/freeswitch/swig -o switch_swig_wrap.cpp mod_java.i

install-data-local:
	cp freeswitch.jar $(DESTDIR)@scriptdir@


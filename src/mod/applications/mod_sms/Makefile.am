include $(top_srcdir)/build/modmake.rulesam
MODNAME=mod_sms

mod_LTLIBRARIES = mod_sms.la
mod_sms_la_SOURCES  = mod_sms.c
mod_sms_la_CFLAGS   = $(AM_CFLAGS)
mod_sms_la_LIBADD   = $(switch_builddir)/libfreeswitch.la
mod_sms_la_LDFLAGS  = -avoid-version -module -no-undefined -shared

noinst_PROGRAMS = test/test_mod_sms

test_test_mod_sms_SOURCES = test/test_mod_sms.c
test_test_mod_sms_CFLAGS = $(AM_CFLAGS) -DSWITCH_TEST_BASE_DIR_FOR_CONF=\"${abs_builddir}/test\" -DSWITCH_TEST_BASE_DIR_OVERRIDE=\"${abs_builddir}/test\"
test_test_mod_sms_LDFLAGS = $(AM_LDFLAGS) -avoid-version -no-undefined $(freeswitch_LDFLAGS) $(switch_builddir)/libfreeswitch.la $(CORE_LIBS) $(APR_LIBS)

TESTS = $(noinst_PROGRAMS)

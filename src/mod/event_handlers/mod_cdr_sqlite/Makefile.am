include $(top_srcdir)/build/modmake.rulesam
MODNAME=mod_cdr_sqlite

mod_LTLIBRARIES = mod_cdr_sqlite.la
mod_cdr_sqlite_la_SOURCES  = mod_cdr_sqlite.c
mod_cdr_sqlite_la_CFLAGS   = $(AM_CFLAGS)
mod_cdr_sqlite_la_LIBADD   = $(switch_builddir)/libfreeswitch.la
mod_cdr_sqlite_la_LDFLAGS  = -avoid-version -module -no-undefined -shared

noinst_PROGRAMS = test/test_mod_cdr_sqlite

test_test_mod_cdr_sqlite_SOURCES = test/test_mod_cdr_sqlite.c
test_test_mod_cdr_sqlite_CFLAGS = $(AM_CFLAGS) -I./ -I../ -DSWITCH_TEST_BASE_DIR_FOR_CONF=\"${abs_builddir}/test\" -DSWITCH_TEST_BASE_DIR_OVERRIDE=\"${abs_builddir}/test\"
test_test_mod_cdr_sqlite_LDFLAGS = $(AM_LDFLAGS) -avoid-version -no-undefined $(freeswitch_LDFLAGS) $(switch_builddir)/libfreeswitch.la $(CORE_LIBS) $(APR_LIBS)

TESTS = $(noinst_PROGRAMS)

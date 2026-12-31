#!/usr/bin/perl
#
# Add this to acl.conf.xml
#
#   <X-PRE-PROCESS cmd="exec" data="$${base_dir}/bin/blacklist.pl"/>
#

use Data::Dumper;
use LWP::Simple;

# infiltrated.net no longer serves its VoIP abuse lists. The addresses now come
# from NetAPI: IPs that attacked its honeypot sensors in the last 48 hours,
# rebuilt every hour (CC BY 4.0, https://netapi.com/compromised-ips/).
# Only the SIP attackers (scans, password guessing, toll fraud):
#   https://netapi.com/api2/?method=compromised&dataset_type=ip&threat=sip-scan,sip-bruteforce,sip-call-attempt
# Fetching over HTTPS needs LWP::Protocol::https.

my @addresses = split(/\n/, get("https://netapi.com/api2/netapi-compromised-ips.txt"));
# No netblock source any more; the list stays, empty, for configurations that use it.
my @netblocks = ();

print "<list name=\"voip-abuse-addresses\" default=\"deny\">\n";
foreach $addr (@addresses) {
    $addr =~ s/\s//g;                            # strip whitespace
    next unless $addr =~ m/\d+\.\d+\.\d+\.\d+/;  # imperfect but useful IP addr check 
    print "  <node type=\"allow\" cidr=\"$addr/32\"/>\n";
}
print "</list>\n";


print "<list name=\"voip-abuse-netblocks\" default=\"deny\">\n";
foreach $netb (@netblocks) {
    $netb =~ s/\s//g;                            # strip whitespace
    next unless $netb =~ m/\d+\.\d+\.\d+\.\d+/;  # imperfect but useful IP addr check
    print "  <node type=\"allow\" cidr=\"$netb\"/>\n";
}
print "</list>\n";

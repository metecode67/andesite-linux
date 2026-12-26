account() { /usr/lib/andesite/sysuser greeter 96 /var/lib/greeter "Login screen" video input render seat audio; }
post_install() { account; service enable greeter; }
post_upgrade() { account; }

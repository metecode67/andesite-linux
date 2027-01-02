# The service shows the splash again while the system shuts down.
post_install() { service enable splash; }
post_upgrade() { service enable splash; }

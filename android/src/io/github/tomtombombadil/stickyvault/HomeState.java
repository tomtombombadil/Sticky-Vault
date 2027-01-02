package io.github.tomtombombadil.stickyvault;

/** What the home page shows. */
final class HomeState {
    static final int UNKNOWN = -1;
    static final int UNLOCKED = 0, LOCKED = 1;                                  // lock
    static final int NOT_A_KEY = 0, A_KEY = 1, KEY_LOST = 2;                    // key
    static final int FINE = 0, NO_PERMISSION = 1, BLUETOOTH_OFF = 2, NOT_PAIRED = 3, PAIR_AGAIN = 4;  // problem

    boolean on;
    boolean live;        // connected, so that is how it is now
    int lock = UNKNOWN;  // what the Sticky said last...
    String since = "";   // ...and when
    boolean locking;     // asked to lock, no answer yet
    String notice = "";  // a lock that failed
    int key = UNKNOWN;
    boolean ask;         // this phone asks its owner before it gives its half of the key
    boolean scan;        // the Sticky waits for a 2FA code
    int problem = FINE;
}

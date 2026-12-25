# Only replace the image-owned login, never a user's custom desktop profile.
if [ -n "${BASH_VERSION:-}" ] && [ ! -e "$HOME/.bash_profile" ] && [ ! -e "$HOME/.bash_login" ] && [ -r "$HOME/.profile" ]; then
    case $(sha256sum < "$HOME/.profile") in
        70658edab8664cc3d1b1b39e223449ade1af48ce24ba73c8955d76c31ddb5730\ *|dad4bc681b2d537e5169ddc1b6cbeadb92a8f9f68ca93800567c52e17b014ad1\ *)
            if [ "${XDG_VTNR:-}" = 1 ] && [ -z "${WAYLAND_DISPLAY:-}" ]; then
                if [ -r /proc/harmosail_desktop_request ]; then cat /proc/harmosail_desktop_request >/dev/null; fi
                # Existing disks gain the compositor without removing user data.
                while [ ! -x /usr/bin/weston ]; do sleep 2; done
                if [ -x /run/harmosail/start-desktop ]; then exec /run/harmosail/start-desktop; fi
                exec /usr/local/lib/harmosail/start-desktop
            fi
            ;;
    esac
fi

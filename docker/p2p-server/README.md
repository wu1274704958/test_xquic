# P2P helper and relay deployment

Run `prepare-context.sh <mqas> <boringssl> <abseil>` on a machine with the repositories and their submodules checked out. The tested BoringSSL revision is `0131ae9d78e42fcc2c1811315e62410ad96d8230` and Abseil revision is `9ac7062b1860d895fb5a8cbf58c3e9ef8f674b5f`. Upload the generated context to the build host and run `docker build --network host -t mqas-p2p-server:local .` there.

The default build base is `nginx:stable` (Debian 13). Override `BASE_IMAGE` with a compatible Debian 13 image. Debian packages use the Aliyun mirror. Place separate `conf.txt`, `cert.pem`, and `key.pem` files under `p2p/` and `relay/` next to `compose.yaml`, then run `docker compose up -d`. The helper needs the public relay address, certificate fingerprint, instance, and ticket key matching the relay configuration. Keep private keys outside the build context. The compose file publishes UDP ports 8084 and 8085.

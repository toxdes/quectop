# Serve the dashboard with nginx

By default, you can open the dashboard only on the hub machine. This guide uses nginx to make it available from other computers over HTTPS.

## Before you start

You need:

- nginx and Certbot, on the same machine as the hub.
- A domain name that points to the machine. This guide uses `quectop.example.com`.
- Your admin key. If you don't have one yet, run `sudo quectop-hub admin enable`.

## Create a password file

The dashboard already asks you to sign in. The password in this section is a second lock in front of it. If you don't want one, skip this section and leave out the two `auth_basic` lines later.

1. Create a user called `me` and choose a password:

	```sh
	printf 'me:%s\n' "$(openssl passwd -apr1)" | sudo tee /etc/nginx/quectop.htpasswd
	```

2. Let only nginx read the file:

	```sh
	sudo chown root:www-data /etc/nginx/quectop.htpasswd
	sudo chmod 640 /etc/nginx/quectop.htpasswd
	```

	On Debian and Ubuntu, nginx runs as `www-data`. On other systems, look for the `user` line in `/etc/nginx/nginx.conf`.

## Add the site

1. Create `/etc/nginx/sites-available/quectop` with this content:

	```nginx
	server {
		listen 80;
		server_name quectop.example.com;
		location / { proxy_pass http://127.0.0.1:7080; }

		auth_basic "quectop";
		auth_basic_user_file /etc/nginx/quectop.htpasswd;

		location ~ /\. { deny all; }
	}
	```

2. Turn on the site and reload nginx:

	```sh
	sudo ln -s /etc/nginx/sites-available/quectop /etc/nginx/sites-enabled/
	sudo nginx -t && sudo systemctl reload nginx
	```

> **Warning:** Always let nginx forward requests to the hub, as shown here. If you point nginx at the hub's data directory instead, visitors skip the dashboard's sign-in.

## Enable HTTPS

Get a certificate:

```sh
sudo certbot --nginx -d quectop.example.com
```

Certbot adds the certificate to the site and redirects HTTP to HTTPS. Don't sign in before this step, because without HTTPS others on the network can read your password.

## Check the site

Open `https://quectop.example.com/`. Enter the nginx user name and password, then sign in to the dashboard with your admin key.

To let other people see the dashboard without the admin key, set a [viewer password](../reference/hub.md#managed-dashboard-access).

| Problem | What to do |
| --- | --- |
| `502 Bad Gateway` | Run `sudo quectop-hub status`. Check that the hub is running and that its `http` address is the one in the nginx site. |
| The dashboard shows no machines | [Add a machine](monitor-another-machine.md) first. |
| The data stops updating | [Check the machine's connection](monitor-another-machine.md#check-the-connection). |

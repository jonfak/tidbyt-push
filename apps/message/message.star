load("render.star", "render")

def main(config):
    msg = config.get("msg", "Hello from my desk!")
    return render.Root(
        child = render.Box(
            child = render.Marquee(
                width = 64,
                child = render.Text(msg, color = "#0ff"),
            ),
        ),
    )

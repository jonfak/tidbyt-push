load("render.star", "render")
load("time.star", "time")

def main(config):
    tz = config.get("tz", "America/New_York")
    now = time.now().in_location(tz)
    return render.Root(
        child = render.Box(
            child = render.Column(
                expanded = True,
                main_align = "space_evenly",
                cross_align = "center",
                children = [
                    render.Text(now.format("3:04 PM"), font = "6x13"),
                    render.Text(now.format("Mon Jan 2"), color = "#888"),
                ],
            ),
        ),
    )

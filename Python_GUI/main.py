import datetime
import tkinter as tk
from matplotlib.ticker import MaxNLocator
import customtkinter as ctk
import pandas as pd
import serial
from matplotlib.backends.backend_tkagg import (FigureCanvasTkAgg,
                                               NavigationToolbar2Tk)
from matplotlib.figure import Figure

try:
    from tkcalendar import DateEntry
    HAS_TKCALENDAR = True
except ImportError as e:
        HAS_TKCALENDAR = False
        print(e)


last_rendered_date: str | None = None
date_var: tk.StringVar | None = None
ser: serial.Serial | None = None
stats_plot_frame = None
date_picker_widget = None
hr_df = pd.DataFrame(columns=["BPM", "Date", "Time"])
steps_df = pd.DataFrame(columns=["Steps", "Date", "Time"])
hr_stats = []

def _on_date_var_changed(*_args):
    """Csak akkor rajzol újra, ha a dátum ténylegesen megváltozott egy érvényes új napra."""
    global last_rendered_date

    if date_var is None:
        return

    raw = date_var.get().strip()
    new_date = None
    for fmt in ("%d-%m-%Y", "%y-%m-%d", "%Y-%m-%d"):
        try:
            new_date = datetime.datetime.strptime(raw, fmt).strftime("%y-%m-%d")
            break
        except ValueError:
            continue

    if new_date is None or new_date == last_rendered_date:
        return

    if (stats_plot_frame is not None and stats_plot_frame.winfo_exists()) or (
        not hr_df.empty or not steps_df.empty
    ):
        last_rendered_date = new_date
        render_selected_day_stats()

def get_selected_date_str() -> str:
    """Visszaadja a naptárban kiválasztott dátumot 'YY-MM-DD' formátumban."""
    if date_picker_widget is None:
        return datetime.date.today().strftime("%y-%m-%d")

    if HAS_TKCALENDAR:
        sel_date: datetime.date = date_picker_widget.get_date()
        return sel_date.strftime("%y-%m-%d")

    raw_val = date_picker_widget.get().strip()
    for fmt in ("%y-%m-%d", "%Y-%m-%d"):
        try:
            parsed = datetime.datetime.strptime(raw_val, fmt).date()
            return parsed.strftime("%y-%m-%d")
        except ValueError:
            continue
    return datetime.date.today().strftime("%y-%m-%d")

def filter_by_date(df: pd.DataFrame, target_date_yy_mm_dd: str) -> pd.DataFrame:
    if df.empty or "Date" not in df.columns:
        return df.copy()
    return df[df["Date"] == target_date_yy_mm_dd].copy()


def compute_hr_stats(hr_day_df: pd.DataFrame):
    if hr_day_df.empty:
        return []
    bpm_vals = pd.to_numeric(hr_day_df["BPM"], errors="coerce").dropna().astype(int)
    if bpm_vals.empty:
        return []
    return [
        int(bpm_vals.min()),
        int(bpm_vals.max()),
        round(float(bpm_vals.mean()), 2),
    ]


def get_hourly_steps_series(steps_day_df: pd.DataFrame) -> pd.Series:
    if steps_day_df.empty:
        return pd.Series(0, index=range(24), dtype=int)

    df = steps_day_df.copy()
    df["Steps"] = pd.to_numeric(df["Steps"], errors="coerce").fillna(0).astype(int)
    df["Hour"] = pd.to_datetime(df["Time"], format="%H:%M:%S", errors="coerce").dt.hour
    df = df.dropna(subset=["Hour"])
    df["Hour"] = df["Hour"].astype(int)

    prev_steps = df["Steps"].shift(1, fill_value=0)
    df["Delta"] = [
        curr if curr < prev else curr - prev
        for curr, prev in zip(df["Steps"], prev_steps)
    ]

    return df.groupby("Hour")["Delta"].sum().reindex(range(24), fill_value=0).astype(int)


def plot_daily_stats(
    parent_frame,
    selected_date_str: str,
    hr_day_df: pd.DataFrame,
    hourly_steps: pd.Series,
    stats_list,
):
    for widget in parent_frame.winfo_children():
        widget.destroy()

    total_steps = int(hourly_steps.sum())
    stats_label_val = stats_list if stats_list else "N/A"
    stats_text = (
        f"Date: 20{selected_date_str} | HR stats (min-max-avg): {stats_label_val} "
        f"| Total daily steps: {total_steps}"
    )
    ctk.CTkLabel(master=parent_frame, text=stats_text, font=("Arial", 12)).pack(pady=5)

    # 1. Napi pulzus vonaldiagram
    hr_card = ctk.CTkFrame(master=parent_frame)
    hr_card.pack(fill="both", expand=True, pady=5)

    fig_hr = Figure(figsize=(8, 3.2), dpi=100)
    ax_hr = fig_hr.add_subplot(111)
    if not hr_day_df.empty:
        bpm_vals = pd.to_numeric(hr_day_df["BPM"], errors="coerce").dropna()
        times_hr = hr_day_df.loc[bpm_vals.index, "Time"]
        ax_hr.plot(times_hr, bpm_vals, marker="o", color="crimson", label="HR (BPM)")
        ax_hr.tick_params(axis="x", rotation=45, labelsize=8)

        if len(bpm_vals) > 0:
            y_min_hr = float(bpm_vals.min())
            y_max_hr = float(bpm_vals.max())
            margin_hr = max(5.0, (y_max_hr - y_min_hr) * 0.18)
            ax_hr.set_ylim(y_min_hr - margin_hr * 0.5, y_max_hr + margin_hr)

            for x_lbl, y_val in zip(times_hr, bpm_vals):
                ax_hr.annotate(
                    f"{int(y_val)}",
                    xy=(x_lbl, y_val),
                    xytext=(0, 6),
                    textcoords="offset points",
                    ha="center",
                    va="bottom",
                    fontsize=8,
                )

    ax_hr.set_title(f"Daily Heart Rate (20{selected_date_str})")
    ax_hr.set_xlabel("Time")
    ax_hr.set_ylabel("BPM")
    ax_hr.grid(True, linestyle="--", alpha=0.4)
    ax_hr.legend(loc="best")
    fig_hr.tight_layout()

    canvas_hr = FigureCanvasTkAgg(fig_hr, master=hr_card)
    canvas_hr.draw()
    toolbar_hr = NavigationToolbar2Tk(canvas_hr, hr_card)
    toolbar_hr.update()
    toolbar_hr.pack(side="top", fill="x")
    canvas_hr.get_tk_widget().pack(fill="both", expand=True)

    # 2. Napi lépésszám óránkénti oszlopdiagram
    st_card = ctk.CTkFrame(master=parent_frame)
    st_card.pack(fill="both", expand=True, pady=5)

    fig_st = Figure(figsize=(8, 3.2), dpi=100)
    ax_st = fig_st.add_subplot(111)
    hours = list(range(24))
    values = hourly_steps.reindex(hours, fill_value=0).values
    bars = ax_st.bar(
        hours,
        values,
        width=1.0,
        align="edge",
        color="#1f6aa5",
        edgecolor="#14375e",
    )
    ax_st.set_xlim(0, 24)
    ax_st.set_xticks(range(25))
    ax_st.set_xticklabels([f"{h:02d}:00" for h in range(25)], rotation=45, ha="right", fontsize=8)
    ax_st.tick_params(axis="x", pad=2)
    ax_st.yaxis.set_major_locator(MaxNLocator(integer=True))

    max_val = int(values.max()) if len(values) > 0 else 0
    ax_st.set_ylim(0, max(1, int((max_val * 1.18) + 0.999)))

    for bar, val in zip(bars, values):
        if val > 0:
            ax_st.annotate(
                f"{int(val)}",
                xy=(bar.get_x() + bar.get_width() / 2, val),
                xytext=(0, 4),
                textcoords="offset points",
                ha="center",
                va="bottom",
                fontsize=8,
            )

    ax_st.set_title(f"Daily Steps per Hour (20{selected_date_str})")
    ax_st.set_xlabel("Hour")
    ax_st.set_ylabel("Steps")
    ax_st.grid(axis="y", linestyle="--", alpha=0.4)
    fig_st.tight_layout()

    canvas_st = FigureCanvasTkAgg(fig_st, master=st_card)
    canvas_st.draw()
    toolbar_st = NavigationToolbar2Tk(canvas_st, st_card)
    toolbar_st.update()
    toolbar_st.pack(side="top", fill="x")
    canvas_st.get_tk_widget().pack(fill="both", expand=True)


def render_selected_day_stats():
    global stats_plot_frame, steps_df, hr_df, last_rendered_date

    selected_date = get_selected_date_str()
    last_rendered_date = selected_date
    hr_day = filter_by_date(hr_df, selected_date)
    steps_day = filter_by_date(steps_df, selected_date)
    day_stats = compute_hr_stats(hr_day)
    hourly_steps = get_hourly_steps_series(steps_day)

    if stats_plot_frame is None or not stats_plot_frame.winfo_exists():
        stats_plot_frame = ctk.CTkFrame(master=main_frame)
        stats_plot_frame.pack(fill="both", expand=True, padx=10, pady=10)

    plot_daily_stats(stats_plot_frame, selected_date, hr_day, hourly_steps, day_stats)


def show_stats():
    """Lekéri az aktuális naplókat az MCU-ról, majd kirajzolja a kiválasztott nap adatait."""
    if serial_is_not_open():
        output_string.set("Turn on communication, before the requests!")
        return
    receive_all()
    render_selected_day_stats()


def _parse_records(raw_block: str, value_col: str):
    """Várható formátum: 'érték YY-MM-DD HH:MM:SS' vesszővel elválasztva."""
    vals = []
    dates = []
    times = []

    items = raw_block.split(",") if raw_block else []
    for item in items:
        parts = item.strip().split(" ")
        if len(parts) == 3:
            val_str, date_str, time_str = parts
            if val_str.strip().isdigit():
                vals.append(int(val_str.strip()))
                dates.append(date_str.strip())
                times.append(time_str.strip())

    return pd.DataFrame({value_col: vals, "Date": dates, "Time": times})


def receive_all():
    global hr_df, steps_df, hr_stats
    if serial_is_not_open():
        output_string.set("Turn on communication, before the requests!")
        return

    ser.write("#1\r\n".encode("utf-8"))
    resp = ser.readline().decode("utf-8", errors="replace").strip()
    if not resp:
        output_string.set("No data")
        return
    splitted = resp.split(";")
    hr_raw = splitted[0] if len(splitted) > 0 else ""
    step_raw = splitted[1] if len(splitted) > 1 else ""

    hr_df = _parse_records(hr_raw, "BPM")
    steps_df = _parse_records(step_raw, "Steps")

    selected_date = get_selected_date_str()
    hr_stats = compute_hr_stats(filter_by_date(hr_df, selected_date))


def serial_is_not_open():
    global ser
    res = (ser and ser.is_open)
    return not res

def save_csv():
    global hr_df, steps_df, ser
    if serial_is_not_open():
        output_string.set("Turn on communication, before the requests!")
        return

    receive_all()
    selected_date = get_selected_date_str()
    hr_day = filter_by_date(hr_df, selected_date)
    steps_day = filter_by_date(steps_df, selected_date)
    day_stats = compute_hr_stats(hr_day)

    if hr_day.empty and steps_day.empty:
        output_string.set(f"No data received for 20{selected_date}!")
        return

    folder = ctk.filedialog.askdirectory()
    if not folder:
        return

    stamp = datetime.datetime.now().strftime("%Y-%m-%d_%H-%M-%S")
    hr_day.to_csv(f"{folder}/hr_20{selected_date}_{stamp}.csv", index=False)
    steps_day.to_csv(f"{folder}/steps_20{selected_date}_{stamp}.csv", index=False)

    hourly_steps = get_hourly_steps_series(steps_day)
    total_steps = int(hourly_steps.sum())
    pd.DataFrame(
        {
            "Date": f"20{selected_date}",
            "BPM(min)": day_stats[0] if day_stats else "",
            "BPM(max)": day_stats[1] if day_stats else "",
            "BPM(avg)": day_stats[2] if day_stats else "",
            "Total_steps": total_steps,
        },
        index=[0],
    ).to_csv(f"{folder}/stats_20{selected_date}_{stamp}.csv", index=False)

    output_string.set(f"Saved data for 20{selected_date} to: {folder}")


def send_actual_time():
    if serial_is_not_open():
        output_string.set("Turn on communication, before the requests!")
        return
    curr_time = str(datetime.datetime.now())[2:-7]
    message = f"#2 {curr_time}\r\n"
    ser.write(message.encode("utf-8"))


def center_window_to_display(screen: ctk, width: int, height: int) -> str:
    screen_width = screen.winfo_screenwidth()
    screen_height = screen.winfo_screenheight()
    x = int((screen_width / 2) - (width / 2))
    y = int((screen_height / 2) - (height / 1.5))
    return f"{width}x{height}+{x}+{y}"


def open_serial_port(port: str = "COM7"):
    global ser
    try:
        ser = serial.Serial(
            port=port,
            baudrate=115200,
            parity=serial.PARITY_NONE,
            stopbits=serial.STOPBITS_ONE,
            bytesize=serial.EIGHTBITS,
            timeout=1,
        )
        output_string.set("Opened serial port" if ser.is_open else "Failed to open serial port")
    except serial.SerialException as e:
        output_string.set(f"Failed to open serial port: {e}")


def off_communication():
    global ser
    if not serial_is_not_open():
        ser.close()
        status_indicator.configure(fg_color="red")
        status.set("MCU communication is off")
        output_string.set("Closed serial port")


def on_communication():
    port = input_field.get().strip().upper()
    open_serial_port(port if port else "COM7")
    if not serial_is_not_open():
        status_indicator.configure(fg_color="green")
        status.set("MCU communication is running")


if __name__ == "__main__":
    ctk.set_appearance_mode("dark")
    ctk.set_default_color_theme("dark-blue")

    window = ctk.CTk()
    window.title("Smartwatch")
    window.iconbitmap("smartwatch.ico")
    window.minsize(700, 500)
    window.geometry(center_window_to_display(window, 900, 600))
    window.bind("<Escape>", lambda e: window.quit())

    main_frame = ctk.CTkScrollableFrame(
        window,
        corner_radius=10,
        scrollbar_button_color="darkblue",
        scrollbar_button_hover_color="white",
    )
    main_frame.pack(fill="both", expand=True, padx=10, pady=10)

    ctk.CTkLabel(master=main_frame, text="SmartWatch GUI", font=("Arial", 20)).pack()

    status_frame = ctk.CTkFrame(master=main_frame)
    status = tk.StringVar(value="MCU communication is off")
    ctk.CTkLabel(master=status_frame, textvariable=status).pack(side="left", padx=10, pady=10)
    status_indicator = ctk.CTkLabel(master=status_frame, fg_color="red", text="", width=50)
    status_indicator.pack(side="right", padx=10, pady=10)
    status_frame.pack()

    port_frame = ctk.CTkFrame(master=main_frame)
    ctk.CTkLabel(master=port_frame, text="MCU serial port").pack(side="left", padx=10, pady=10)
    input_field = ctk.CTkEntry(master=port_frame, width=80)
    input_field.insert(0, "COM7")
    input_field.pack(side="right", padx=10, pady=10)
    port_frame.pack()

    date_frame = ctk.CTkFrame(master=main_frame)
    ctk.CTkLabel(master=date_frame, text="Select date").pack(side="left", padx=10, pady=10)
    today = datetime.date.today()
    date_var = tk.StringVar(value=today.strftime("%y-%m-%d"))

    if HAS_TKCALENDAR:
        date_picker_widget = DateEntry(
            master=date_frame,
            width=12,
            year=today.year,
            month=today.month,
            day=today.day,
            date_pattern="dd-mm-yyyy",
            textvariable=date_var,
        )
    else:
        date_picker_widget = ctk.CTkEntry(
            master=date_frame,
            width=100,
            textvariable=date_var,
        )

    date_var.trace_add("write", _on_date_var_changed)
    date_picker_widget.pack(side="right", padx=10, pady=10)
    date_frame.pack()

    btn_frame = ctk.CTkFrame(master=main_frame)
    ctk.CTkButton(master=btn_frame, text="Serial on", command=on_communication).pack(side="left", padx=10, pady=10)
    ctk.CTkButton(master=btn_frame, text="Serial off", command=off_communication).pack(side="left", padx=10, pady=10)
    ctk.CTkButton(master=btn_frame, text="Sync date and time", command=send_actual_time).pack(side="right", padx=10,
                                                                                            pady=10)
    ctk.CTkButton(master=btn_frame, text="Show daily statistics", command=show_stats).pack(side="right", padx=10,
                                                                                            pady=10)
    ctk.CTkButton(master=btn_frame, text="Save datas to CSV", command=save_csv).pack(side="right", padx=10,
                                                                                          pady=10)
    btn_frame.pack(pady=10)

    output_string = tk.StringVar()
    ctk.CTkLabel(main_frame, textvariable=output_string, font=("Arial", 12)).pack(pady=5)

    window.mainloop()

if not serial_is_not_open():
    ser.close()